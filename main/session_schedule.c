#include "session_schedule.h"

#include <stddef.h>
#include <stdint.h>

esp_err_t session_schedule_init(session_schedule_t *schedule, TickType_t now,
                                TickType_t meter_interval,
                                TickType_t sound_interval)
{
    if (schedule == NULL || meter_interval == 0U || sound_interval == 0U ||
        meter_interval > INT32_MAX || sound_interval > INT32_MAX) {
        return ESP_ERR_INVALID_ARG;
    }
    *schedule = (session_schedule_t){
        .meter_interval = meter_interval,
        .sound_interval = sound_interval,
        .next_meter_check_at = now + meter_interval,
        .next_sound_check_at = now + sound_interval,
    };
    return ESP_OK;
}

static bool consume_deadline(TickType_t now, TickType_t interval,
                             TickType_t *deadline)
{
    const TickType_t elapsed = now - *deadline;
    if ((int32_t)elapsed < 0) {
        return false;
    }
    *deadline += (elapsed / interval + 1U) * interval;
    return true;
}

session_schedule_due_t session_schedule_poll(session_schedule_t *schedule,
                                             TickType_t now, bool sound_paused)
{
    session_schedule_due_t due = {0};
    if (schedule == NULL) {
        return due;
    }
    due.meter_check = consume_deadline(now, schedule->meter_interval,
                                       &schedule->next_meter_check_at);
    if (sound_paused) {
        schedule->next_sound_check_at = now + schedule->sound_interval;
    } else {
        due.sound_check = consume_deadline(now, schedule->sound_interval,
                                           &schedule->next_sound_check_at);
    }
    return due;
}
