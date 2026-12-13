#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "beep_config.h"
#include "device_config.h"
#include "last_session.h"
#include "session_timing_config.h"
#include "settings_store.h"
#include "timezone_config.h"
#include "ui_theme_config.h"

/* Single-operation NVS fake with staged writes and injected operation failures.
 * Processes are restarted by the runner for each boot scenario.
 */
static uint64_t saved_scalar;
static uint64_t staged_scalar;
static bool have_scalar;
static bool scalar_pending;
static unsigned writes;
static unsigned handles;
static unsigned char saved_blob[128];
static unsigned char staged_blob[128];
static size_t blob_size;
static size_t staged_size;
static bool fail_commit;
static bool fail_open;
static bool fail_read;
static bool fail_write;
static bool shrink_blob_on_read;

esp_err_t nvs_open(const char *ns, nvs_open_mode_t mode, nvs_handle_t *handle)
{
    (void)mode;
    assert(ns != NULL);
    if (fail_open)
        return ESP_FAIL;
    *handle = ++handles;
    return ESP_OK;
}
void nvs_close(nvs_handle_t handle)
{
    assert(handle != 0 && handles == 1);
    --handles;
    scalar_pending = false;
    staged_size = 0;
}
esp_err_t nvs_get_u64(nvs_handle_t handle, const char *key, uint64_t *value)
{
    assert(handle && key && value);
    if (fail_read)
        return ESP_FAIL;
    if (!have_scalar)
        return ESP_ERR_NVS_NOT_FOUND;
    *value = saved_scalar;
    return ESP_OK;
}
esp_err_t nvs_set_u64(nvs_handle_t handle, const char *key, uint64_t value)
{
    assert(handle && key);
    if (fail_write)
        return ESP_FAIL;
    ++writes;
    scalar_pending = true;
    staged_scalar = value;
    return ESP_OK;
}
esp_err_t nvs_get_blob(nvs_handle_t handle, const char *key, void *data,
                       size_t *size)
{
    assert(handle && key && size);
    if (fail_read)
        return ESP_FAIL;
    if (blob_size == 0)
        return ESP_ERR_NVS_NOT_FOUND;
    if (data != NULL) {
        if (shrink_blob_on_read)
            --blob_size;
        if (*size < blob_size)
            return ESP_ERR_INVALID_SIZE;
        memcpy(data, saved_blob, blob_size);
    }
    *size = blob_size;
    return ESP_OK;
}
esp_err_t nvs_set_blob(nvs_handle_t handle, const char *key, const void *data,
                       size_t size)
{
    assert(handle && key && size <= sizeof(staged_blob));
    if (fail_write)
        return ESP_FAIL;
    ++writes;
    memcpy(staged_blob, data, size);
    staged_size = size;
    return ESP_OK;
}
esp_err_t nvs_commit(nvs_handle_t handle)
{
    assert(handle);
    if (fail_commit)
        return ESP_FAIL;
    if (scalar_pending) {
        saved_scalar = staged_scalar;
        have_scalar = true;
    }
    if (staged_size) {
        memcpy(saved_blob, staged_blob, staged_size);
        blob_size = staged_size;
    }
    return ESP_OK;
}

static void check_beep(const char *scenario)
{
    if (strcmp(scenario, "valid") == 0) {
        have_scalar = true;
        saved_scalar = 1000000U | (UINT64_C(5) << 32) | (UINT64_C(100) << 40) |
                       (UINT64_C(1) << 49);
    } else if (strcmp(scenario, "invalid") == 0) {
        have_scalar = true;
        saved_scalar = UINT64_MAX;
    }
    assert(beep_config_init() == ESP_OK);
    beep_config_t config;
    assert(beep_config_get(&config) == ESP_OK);
    assert(config.after_litres ==
           (strcmp(scenario, "valid") == 0 ? 1000000U : 10U));
    assert(config.count == (strcmp(scenario, "valid") == 0 ? 5U : 2U));
    if (strcmp(scenario, "valid") == 0) {
        assert(config.volume == 100 && !config.session_start_chime_enabled &&
               config.session_end_chime_enabled);
    } else {
        assert(config.volume == 80 && config.session_start_chime_enabled &&
               config.session_end_chime_enabled);
    }
    const beep_config_t original = config;
    config.after_litres = 1234;
    config.count = 3;
    config.volume = 65;
    fail_commit = true;
    assert(beep_config_save(&config) == ESP_FAIL);
    beep_config_t active;
    assert(beep_config_get(&active) == ESP_OK);
    assert(active.after_litres == original.after_litres);
    fail_commit = false;
    assert(beep_config_save(&config) == ESP_OK);
    const unsigned prior_writes = writes;
    assert(beep_config_save(&config) == ESP_OK);
    assert(writes == prior_writes);
    assert((saved_scalar & UINT32_MAX) == 1234);
    config.count = 0;
    assert(beep_config_save(&config) == ESP_ERR_INVALID_ARG);
}

static void check_timing(void)
{
    session_timing_config_t defaults;
    assert(session_timing_config_get_defaults(NULL) == ESP_ERR_INVALID_ARG);
    assert(session_timing_config_get_defaults(&defaults) == ESP_OK);
    assert(session_timing_config_get(&defaults) == ESP_ERR_INVALID_STATE);
    assert(writes == 0 && handles == 0);
    assert(session_timing_config_init() == ESP_OK);
    session_timing_config_t initial;
    assert(session_timing_config_get(&initial) == ESP_OK);
    assert(memcmp(&initial, &defaults, sizeof(initial)) == 0);
    session_timing_config_t config = {60, 60, 10, 3600};
    assert(session_timing_config_save(&config) == ESP_OK);
    assert(saved_scalar == (UINT64_C(60) | (UINT64_C(60) << 16) |
                            (UINT64_C(10) << 32) | (UINT64_C(3600) << 48)));
    config.meter_idle_timeout_seconds = 3601;
    assert(session_timing_config_save(&config) == ESP_ERR_INVALID_ARG);
    assert(session_timing_config_get(&config) == ESP_OK);
    assert(config.meter_idle_timeout_seconds == 3600);
    fail_read = true;
    session_timing_config_t unchanged_defaults;
    assert(session_timing_config_get_defaults(&unchanged_defaults) == ESP_OK);
    assert(memcmp(&unchanged_defaults, &defaults, sizeof(defaults)) == 0);
    assert(session_timing_config_get(&config) == ESP_OK);
    assert(config.meter_idle_timeout_seconds == 3600);
    fail_read = false;
}

static void check_session(void)
{
    last_session_t session;
    assert(last_session_load(NULL) == ESP_ERR_INVALID_ARG);
    assert(last_session_load(&session) == ESP_OK && !session.valid);
    assert(last_session_save(12, 10, NULL) == ESP_ERR_INVALID_ARG);
    assert(last_session_save(UINT32_MAX, UINT32_MAX, &session) == ESP_OK);
    assert(last_session_load(&session) == ESP_OK && session.valid);
    assert(session.litres == UINT32_MAX &&
           session.duration_seconds == UINT32_MAX);
    assert(last_session_save(12, 89, &session) == ESP_OK);
    assert(blob_size == 16);
    assert(last_session_load(&session) == ESP_OK && session.valid);
    assert(session.litres == 12 && session.duration_seconds == 89);
    fail_commit = true;
    assert(last_session_save(99, 999, &session) == ESP_FAIL);
    assert(session.litres == 12 && session.duration_seconds == 89);
    assert(last_session_load(&session) == ESP_OK && session.litres == 12 &&
           session.duration_seconds == 89);
    fail_commit = false;
    --blob_size;
    assert(last_session_load(&session) == ESP_ERR_INVALID_SIZE &&
           !session.valid);
    ++blob_size;
    shrink_blob_on_read = true;
    assert(last_session_load(&session) == ESP_ERR_INVALID_SIZE &&
           !session.valid);
    shrink_blob_on_read = false;
    ++blob_size;
    ++blob_size;
    assert(last_session_load(&session) == ESP_ERR_INVALID_SIZE &&
           !session.valid);
    --blob_size;
    const uint64_t invalid_timestamps[] = {0, 1, UINT64_MAX};
    for (size_t i = 0;
         i < sizeof(invalid_timestamps) / sizeof(invalid_timestamps[0]); ++i) {
        memcpy(saved_blob, &invalid_timestamps[i], sizeof(uint64_t));
        assert(last_session_load(&session) == ESP_OK && session.valid);
        assert(session.litres == 12 && session.duration_seconds == 89);
        assert(!session.time_valid && session.epoch_seconds == 0);
    }
    assert(last_session_save(0, 0, &session) == ESP_OK);
    assert(last_session_load(&session) == ESP_OK && session.valid &&
           session.litres == 0 && session.duration_seconds == 0);
}

static void check_store_errors(void)
{
    uint64_t scalar = 0;
    unsigned char record[8] = {0};
    assert(settings_store_read_u64("key", NULL) == ESP_ERR_INVALID_ARG);
    assert(settings_store_write_u64(NULL, 1) == ESP_ERR_INVALID_ARG);
    assert(settings_store_read_blob(NULL, "key", record, sizeof(record)) ==
           ESP_ERR_INVALID_ARG);
    assert(settings_store_read_blob("test", "key", record, 0) ==
           ESP_ERR_INVALID_ARG);
    assert(settings_store_write_blob("test", "key", NULL, sizeof(record)) ==
           ESP_ERR_INVALID_ARG);
    assert(settings_store_read_u64("key", &scalar) == ESP_ERR_NVS_NOT_FOUND);
    assert(settings_store_read_blob("test", "key", record, sizeof(record)) ==
           ESP_ERR_NVS_NOT_FOUND);

    bool *failures[] = {&fail_open, &fail_read, &fail_write, &fail_commit};
    for (size_t i = 0; i < sizeof(failures) / sizeof(failures[0]); ++i) {
        *failures[i] = true;
        if (i < 2) {
            assert(settings_store_read_u64("key", &scalar) == ESP_FAIL);
            assert(settings_store_read_blob("test", "key", record,
                                            sizeof(record)) == ESP_FAIL);
        }
        assert(settings_store_write_u64("key", 123) == ESP_FAIL);
        /* Blob writes do not read the previous record. */
        if (fail_read) {
            fail_read = false;
            assert(handles == 0);
            continue;
        }
        assert(settings_store_write_blob("test", "key", record,
                                         sizeof(record)) == ESP_FAIL);
        *failures[i] = false;
        assert(handles == 0 && !have_scalar && blob_size == 0);
    }
    assert(settings_store_write_u64("key", 123) == ESP_OK);
    assert(settings_store_read_u64("key", &scalar) == ESP_OK && scalar == 123);
    assert(settings_store_write_blob("test", "key", record, sizeof(record)) ==
           ESP_OK);
    assert(settings_store_read_blob("test", "key", record, sizeof(record)) ==
           ESP_OK);
}

static void check_timezone(const char *scenario)
{
    timezone_config_zone_t zone;
    assert(timezone_config_get(&zone) == ESP_ERR_INVALID_STATE);
    if (strcmp(scenario, "timezone-saved") == 0) {
        have_scalar = true;
        saved_scalar = TIMEZONE_CONFIG_JAPAN;
    } else if (strcmp(scenario, "timezone-invalid") == 0) {
        have_scalar = true;
        saved_scalar = UINT64_MAX;
    }
    assert(timezone_config_init() == ESP_OK);
    assert(timezone_config_get(&zone) == ESP_OK);
    assert(zone == (strcmp(scenario, "timezone-saved") == 0
                        ? TIMEZONE_CONFIG_JAPAN
                        : TIMEZONE_CONFIG_UK));
    assert(timezone_config_get(NULL) == ESP_ERR_INVALID_ARG);
    assert(timezone_config_save(TIMEZONE_CONFIG_ZONE_COUNT) ==
           ESP_ERR_INVALID_ARG);
    assert(timezone_config_save(TIMEZONE_CONFIG_UTC) == ESP_OK);
    char formatted[32];
    const time_t timestamp = 1704067200; /* 2024-01-01 00:00 UTC */
    assert(timezone_config_format_datetime(timestamp, formatted,
                                           sizeof(formatted)));
    assert(strcmp(formatted, "01 Jan 2024  00:00") == 0);
    assert(timezone_config_format_short_datetime(timestamp, formatted,
                                                 sizeof(formatted)));
    assert(strcmp(formatted, "01 Jan 00:00") == 0);
    assert(timezone_config_save(TIMEZONE_CONFIG_JAPAN) == ESP_OK);
    fail_commit = true;
    assert(timezone_config_save(TIMEZONE_CONFIG_UTC) == ESP_FAIL);
    fail_commit = false;
    assert(saved_scalar == TIMEZONE_CONFIG_JAPAN);
    assert(timezone_config_get(&zone) == ESP_OK &&
           zone == TIMEZONE_CONFIG_JAPAN);
    assert(timezone_config_format_datetime(timestamp, formatted,
                                           sizeof(formatted)));
    assert(strcmp(formatted, "01 Jan 2024  09:00") == 0);
    assert(!timezone_config_format_datetime(timestamp, formatted, 1));
    assert(formatted[0] == '\0');
    assert(!timezone_config_format_datetime(timestamp, NULL, 0));
    assert(timezone_config_init() == ESP_OK);
    assert(timezone_config_get(&zone) == ESP_OK &&
           zone == TIMEZONE_CONFIG_JAPAN);
}

static unsigned theme_changes;

static void theme_changed(void *context)
{
    assert(context == &theme_changes);
    ui_theme_t theme;
    assert(ui_theme_config_get(&theme) == ESP_OK);
    assert((uint64_t)theme == saved_scalar);
    ++theme_changes;
}

static void check_theme(const char *scenario)
{
    ui_theme_t theme;
    assert(ui_theme_config_get(&theme) == ESP_ERR_INVALID_STATE);
    assert(ui_theme_config_save(UI_THEME_DARK) == ESP_ERR_INVALID_STATE);
    assert(ui_theme_config_set_change_callback(theme_changed, &theme_changes) ==
           ESP_ERR_INVALID_STATE);
    if (strcmp(scenario, "theme-saved") == 0) {
        have_scalar = true;
        saved_scalar = UI_THEME_DARK;
    } else if (strcmp(scenario, "theme-invalid") == 0) {
        have_scalar = true;
        saved_scalar = UINT64_MAX;
    } else if (strcmp(scenario, "theme-read-error") == 0) {
        fail_read = true;
    }
    assert(ui_theme_config_init() == ESP_OK);
    fail_read = false;
    assert(ui_theme_config_get(&theme) == ESP_OK);
    assert(theme == (strcmp(scenario, "theme-saved") == 0 ? UI_THEME_DARK
                                                          : UI_THEME_LIGHT));
    const ui_theme_t original = theme;
    const ui_theme_t next =
        theme == UI_THEME_LIGHT ? UI_THEME_DARK : UI_THEME_LIGHT;
    assert(ui_theme_config_get(NULL) == ESP_ERR_INVALID_ARG);
    assert(ui_theme_config_save((ui_theme_t)-1) == ESP_ERR_INVALID_ARG);
    assert(ui_theme_config_save((ui_theme_t)2) == ESP_ERR_INVALID_ARG);
    assert(ui_theme_config_set_change_callback(theme_changed, &theme_changes) ==
           ESP_OK);
    assert(ui_theme_config_save(next) == ESP_OK);
    assert(saved_scalar == (uint64_t)next && theme_changes == 1U);
    assert(ui_theme_config_save(next) == ESP_OK && theme_changes == 1U);
    const unsigned previous_writes = writes;
    assert(ui_theme_config_save(next) == ESP_OK && writes == previous_writes);
    fail_commit = true;
    assert(ui_theme_config_save(original) == ESP_FAIL);
    fail_commit = false;
    assert(ui_theme_config_get(&theme) == ESP_OK && theme == next);
    assert(saved_scalar == (uint64_t)next && theme_changes == 1U);
    fail_open = true;
    assert(ui_theme_config_save(original) == ESP_FAIL);
    fail_open = false;
    assert(ui_theme_config_get(&theme) == ESP_OK && theme == next);
    assert(theme_changes == 1U);
    assert(ui_theme_config_set_change_callback(NULL, NULL) == ESP_OK);
    assert(ui_theme_config_save(original) == ESP_OK && theme_changes == 1U);
    assert(ui_theme_config_init() == ESP_OK);
    assert(ui_theme_config_get(&theme) == ESP_OK && theme == original);
    assert(strcmp(ui_theme_config_name(UI_THEME_LIGHT), "light") == 0);
    assert(strcmp(ui_theme_config_name(UI_THEME_DARK), "dark") == 0);
    assert(strcmp(ui_theme_config_name((ui_theme_t)2), "unknown") == 0);
}

static void check_device(const char *scenario)
{
    device_config_t config = {0};
    assert(device_config_get(&config) == ESP_ERR_INVALID_STATE);
    assert(device_config_save(&config) == ESP_ERR_INVALID_STATE);
    if (strcmp(scenario, "device-saved") == 0) {
        strcpy(config.location, "Ground floor");
        memcpy(saved_blob, &config, sizeof(config));
        blob_size = sizeof(config);
    } else if (strcmp(scenario, "device-invalid") == 0) {
        memset(saved_blob, 'x', sizeof(config));
        blob_size = sizeof(config);
    } else if (strcmp(scenario, "device-short") == 0) {
        blob_size = 4U;
    } else if (strcmp(scenario, "device-read-error") == 0) {
        fail_read = true;
    }
    assert(device_config_init() == ESP_OK);
    fail_read = false;
    assert(device_config_get(&config) == ESP_OK);
    assert(strcmp(config.location, strcmp(scenario, "device-saved") == 0
                                       ? "Ground floor"
                                       : "") == 0);
    assert(writes == 0U);
    assert(device_config_get(NULL) == ESP_ERR_INVALID_ARG);
    assert(device_config_save(NULL) == ESP_ERR_INVALID_ARG);

    strcpy(config.location, " Ground floor ");
    assert(device_config_save(&config) == ESP_OK);
    assert(device_config_get(&config) == ESP_OK);
    assert(strcmp(config.location, "Ground floor") == 0);
    const unsigned previous_writes = writes;
    assert(device_config_save(&config) == ESP_OK && writes == previous_writes);
    char name[DEVICE_NAME_SIZE];
    char hostname[DEVICE_HOSTNAME_SIZE];
    assert(device_config_get_name(NULL, name, sizeof(name)) == ESP_OK);
    assert(strcmp(name, "Shower Monitor - Ground floor") == 0);
    assert(device_config_format_hostname(name, hostname, sizeof(hostname)) ==
           ESP_OK);
    assert(strcmp(hostname, "shower-monitor-ground-floor") == 0);
    assert(device_config_get_name("Upstairs Bath #2", name, sizeof(name)) ==
           ESP_OK);
    assert(strcmp(name, "Upstairs Bath #2") == 0);
    assert(device_config_format_hostname(name, hostname, sizeof(hostname)) ==
           ESP_OK);
    assert(strcmp(hostname, "upstairs-bath-2") == 0);

    strcpy(config.location, "Upstairs");
    fail_commit = true;
    assert(device_config_save(&config) == ESP_FAIL);
    fail_commit = false;
    fail_write = true;
    assert(device_config_save(&config) == ESP_FAIL);
    fail_write = false;
    fail_open = true;
    assert(device_config_save(&config) == ESP_FAIL);
    fail_open = false;
    assert(device_config_get(&config) == ESP_OK);
    assert(strcmp(config.location, "Ground floor") == 0);

    const char *invalid[] = {"Line\nfeed",      "Tab\t",    "\x7f",
                             "\xc0\xaf",        "\xe2\x82", "\xed\xa0\x80",
                             "\xf4\x90\x80\x80"};
    for (size_t index = 0; index < sizeof(invalid) / sizeof(invalid[0]);
         ++index) {
        strcpy(config.location, invalid[index]);
        assert(device_config_save(&config) == ESP_ERR_INVALID_ARG);
    }
    memset(config.location, 'x', sizeof(config.location));
    assert(device_config_save(&config) == ESP_ERR_INVALID_ARG);
    config.location[sizeof(config.location) - 1U] = '\0';
    assert(device_config_save(&config) == ESP_OK);
    assert(device_config_get_name(NULL, name, sizeof(name)) == ESP_OK);
    assert(strlen(name) == DEVICE_NAME_SIZE - 1U);
    struct {
        char hostname[DEVICE_HOSTNAME_SIZE];
        unsigned char canary;
    } bounded = {.canary = 0x5aU};
    assert(device_config_format_hostname(name, bounded.hostname,
                                         sizeof(bounded.hostname)) == ESP_OK);
    assert(strlen(bounded.hostname) == DEVICE_HOSTNAME_SIZE - 1U &&
           bounded.canary == 0x5aU);
    assert(bounded.hostname[0] != '-' &&
           bounded.hostname[strlen(bounded.hostname) - 1U] != '-');

    strcpy(config.location, "Étage 1 🛁");
    assert(device_config_save(&config) == ESP_OK);
    assert(device_config_get_name(NULL, name, sizeof(name)) == ESP_OK);
    assert(strcmp(name, "Shower Monitor - Étage 1 🛁") == 0);
    assert(device_config_format_hostname("浴室", hostname, sizeof(hostname)) ==
           ESP_OK);
    assert(strcmp(hostname, "shower-monitor") == 0);
    assert(device_config_format_hostname("  Bath___ #2  ", hostname,
                                         sizeof(hostname)) == ESP_OK);
    assert(strcmp(hostname, "bath-2") == 0);

    strcpy(config.location, "   ");
    assert(device_config_save(&config) == ESP_OK);
    assert(device_config_get_name("", name, sizeof(name)) == ESP_OK);
    assert(strcmp(name, "Shower Monitor") == 0);
    assert(device_config_get(&config) == ESP_OK && config.location[0] == '\0');
    assert(device_config_format_hostname(name, hostname, sizeof(hostname)) ==
           ESP_OK);
    assert(strcmp(hostname, "shower-monitor") == 0);
    assert(device_config_get_name(NULL, NULL, 0U) == ESP_ERR_INVALID_ARG);
    assert(device_config_get_name(NULL, name, 2U) == ESP_ERR_INVALID_SIZE);
    assert(device_config_format_hostname(NULL, hostname, 2U) ==
           ESP_ERR_INVALID_ARG);
    assert(device_config_init() == ESP_OK);
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    assert(settings_store_read_u64(NULL, NULL) == ESP_ERR_INVALID_ARG);
    if (strcmp(argv[1], "timing") == 0)
        check_timing();
    else if (strcmp(argv[1], "session") == 0)
        check_session();
    else if (strcmp(argv[1], "errors") == 0)
        check_store_errors();
    else if (strncmp(argv[1], "timezone", 8) == 0)
        check_timezone(argv[1]);
    else if (strncmp(argv[1], "device", 6) == 0)
        check_device(argv[1]);
    else if (strncmp(argv[1], "theme", 5) == 0)
        check_theme(argv[1]);
    else
        check_beep(argv[1]);
    assert(handles == 0);
    puts("Storage checks passed");
    return 0;
}
