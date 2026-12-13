#include "last_session.h"

#include <stddef.h>
#include <time.h>

#include "settings_store.h"

#define LAST_SESSION_NAMESPACE "session_v1"
#define LAST_SESSION_KEY "record"
#define LAST_SESSION_MIN_EPOCH UINT64_C(1577836800)

/* The namespace versions this layout. Epoch zero means time is unavailable. */
typedef struct {
    uint64_t epoch_seconds;
    uint32_t litres;
    uint32_t duration_seconds;
} stored_session_t;
_Static_assert(sizeof(stored_session_t) == 16, "NVS record layout changed");

esp_err_t last_session_load(last_session_t *session)
{
    if (session == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    *session = (last_session_t){0};

    stored_session_t record = {0};
    const esp_err_t err = settings_store_read_blob(
        LAST_SESSION_NAMESPACE, LAST_SESSION_KEY, &record, sizeof(record));
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        return ESP_OK;
    }
    if (err != ESP_OK) {
        return err;
    }
    session->valid = true;
    session->litres = record.litres;
    session->duration_valid = true;
    session->duration_seconds = record.duration_seconds;
    session->time_valid = record.epoch_seconds >= LAST_SESSION_MIN_EPOCH &&
                          record.epoch_seconds <= INT64_MAX;
    session->epoch_seconds = session->time_valid ? record.epoch_seconds : 0U;
    return ESP_OK;
}

esp_err_t last_session_save(uint32_t litres, uint32_t duration_seconds,
                            last_session_t *session)
{
    if (session == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    const time_t now = time(NULL);
    const bool time_valid = now >= (time_t)LAST_SESSION_MIN_EPOCH;
    const stored_session_t record = {
        .epoch_seconds = time_valid ? (uint64_t)now : 0U,
        .litres = litres,
        .duration_seconds = duration_seconds,
    };

    const esp_err_t err = settings_store_write_blob(
        LAST_SESSION_NAMESPACE, LAST_SESSION_KEY, &record, sizeof(record));
    if (err == ESP_OK) {
        *session = (last_session_t){
            .valid = true,
            .litres = litres,
            .time_valid = time_valid,
            .epoch_seconds = record.epoch_seconds,
            .duration_valid = true,
            .duration_seconds = duration_seconds,
        };
    }
    return err;
}
