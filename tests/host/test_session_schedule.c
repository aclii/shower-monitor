#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "session_schedule.h"

static void test_wakeup_cadence(uint32_t mqtt_interval_seconds,
                                uint32_t meter_interval_seconds,
                                uint32_t sound_interval_seconds)
{
    session_schedule_t schedule;
    assert(session_schedule_init(&schedule, 0, meter_interval_seconds * 1000U,
                                 sound_interval_seconds * 1000U) == ESP_OK);
    unsigned int refresh_count = 0U;
    unsigned int expected_refresh_count = 0U;
    for (uint32_t second = 1U; second <= 120U; ++second) {
        const bool meter_due = second % meter_interval_seconds == 0U;
        const bool sound_due = second % sound_interval_seconds == 0U;
        const bool mqtt_wakeup =
            mqtt_interval_seconds > 0U && second % mqtt_interval_seconds == 0U;
        const bool button_wakeup = second % 7U == 0U;
        if (meter_due || sound_due) {
            ++expected_refresh_count;
        }
        if (!meter_due && !sound_due && !mqtt_wakeup && !button_wakeup) {
            continue;
        }
        /* Include both MQTT and unrelated wakes, even before the baseline.
         * Packet payload changes do not participate in display scheduling. */
        const session_schedule_due_t due =
            session_schedule_poll(&schedule, second * 1000U, false);
        assert(due.meter_check == meter_due);
        assert(due.sound_check == sound_due);
        if (due.meter_check || due.sound_check) {
            ++refresh_count;
        }
        /* Coalesced notifications at the same instant cannot repeat work. */
        const session_schedule_due_t repeated =
            session_schedule_poll(&schedule, second * 1000U, false);
        assert(!repeated.meter_check && !repeated.sound_check);
    }
    assert(refresh_count == expected_refresh_count);
    assert(refresh_count ==
           (meter_interval_seconds == sound_interval_seconds ? 8U : 16U));
}

static void test_delayed_checks(void)
{
    session_schedule_t schedule;
    assert(session_schedule_init(&schedule, 1000U, 10000U, 15000U) == ESP_OK);
    session_schedule_due_t due =
        session_schedule_poll(&schedule, 12500U, false);
    assert(due.meter_check && !due.sound_check);
    assert(schedule.next_meter_check_at == 21000U);
    assert(schedule.next_sound_check_at == 16000U);

    /* Slow work skips missed periods and retains the original phase. */
    due = session_schedule_poll(&schedule, 57500U, false);
    assert(due.meter_check && due.sound_check);
    assert(schedule.next_meter_check_at == 61000U);
    assert(schedule.next_sound_check_at == 61000U);
    due = session_schedule_poll(&schedule, 57500U, false);
    assert(!due.meter_check && !due.sound_check);
    due = session_schedule_poll(&schedule, 61000U, false);
    assert(due.meter_check && due.sound_check);
}

static void test_menu_pause(void)
{
    session_schedule_t schedule;
    assert(session_schedule_init(&schedule, 0, 10000U, 15000U) == ESP_OK);
    session_schedule_due_t due = session_schedule_poll(&schedule, 5000U, true);
    assert(!due.meter_check && !due.sound_check);
    due = session_schedule_poll(&schedule, 10000U, true);
    assert(due.meter_check && !due.sound_check);
    due = session_schedule_poll(&schedule, 35000U, true);
    assert(due.meter_check && !due.sound_check);
    assert(schedule.next_meter_check_at == 40000U);
    assert(schedule.next_sound_check_at == 50000U);
    due = session_schedule_poll(&schedule, 40000U, false);
    assert(due.meter_check && !due.sound_check);
    due = session_schedule_poll(&schedule, 49999U, false);
    assert(!due.meter_check && !due.sound_check);
    due = session_schedule_poll(&schedule, 50000U, false);
    assert(due.meter_check && due.sound_check);
}

static void test_tick_rollover(void)
{
    session_schedule_t schedule;
    const TickType_t start = UINT32_MAX - 5000U;
    assert(session_schedule_init(&schedule, start, 10000U, 15000U) == ESP_OK);
    session_schedule_due_t due = session_schedule_poll(&schedule, start, false);
    assert(!due.meter_check && !due.sound_check);
    due = session_schedule_poll(&schedule, start + 9999U, false);
    assert(!due.meter_check && !due.sound_check);
    due = session_schedule_poll(&schedule, start + 10000U, false);
    assert(due.meter_check && !due.sound_check);
    due = session_schedule_poll(&schedule, start + 15000U, false);
    assert(!due.meter_check && due.sound_check);
    due = session_schedule_poll(&schedule, start + 30000U, false);
    assert(due.meter_check && due.sound_check);
    assert(schedule.next_meter_check_at == start + 40000U);
    assert(schedule.next_sound_check_at == start + 45000U);
}

static void test_invalid_arguments(void)
{
    session_schedule_t schedule;
    assert(session_schedule_init(&schedule, 0, 1U, INT32_MAX) == ESP_OK);
    const session_schedule_t original = schedule;
    assert(session_schedule_init(NULL, 0, 1000U, 1000U) == ESP_ERR_INVALID_ARG);
    assert(session_schedule_init(&schedule, 0, 0U, 1000U) ==
           ESP_ERR_INVALID_ARG);
    assert(session_schedule_init(&schedule, 0, 1000U, 0U) ==
           ESP_ERR_INVALID_ARG);
    assert(session_schedule_init(&schedule, 0, UINT32_MAX, 1000U) ==
           ESP_ERR_INVALID_ARG);
    assert(session_schedule_init(&schedule, 0, 1000U, UINT32_MAX) ==
           ESP_ERR_INVALID_ARG);
    assert(memcmp(&schedule, &original, sizeof(schedule)) == 0);
    const session_schedule_due_t due = session_schedule_poll(NULL, 0, false);
    assert(!due.meter_check && !due.sound_check);
}

int main(void)
{
    const uint32_t mqtt_intervals[] = {0U, 1U, 8U, 31U};
    for (size_t i = 0; i < sizeof(mqtt_intervals) / sizeof(mqtt_intervals[0]);
         ++i) {
        test_wakeup_cadence(mqtt_intervals[i], 15U, 15U);
        test_wakeup_cadence(mqtt_intervals[i], 10U, 15U);
    }
    test_delayed_checks();
    test_menu_pause();
    test_tick_rollover();
    test_invalid_arguments();
    puts("Session schedule checks passed");
    return 0;
}
