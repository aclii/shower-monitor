#include <assert.h>
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include "session_tracker.h"

int main(void)
{
    session_tracker_t tracker;
    session_tracker_reset(&tracker);
    assert(session_tracker_get_litres(&tracker) == 0);
    assert(session_tracker_update(&tracker, 0, NAN) == SESSION_TRACKER_IGNORED);
    assert(!tracker.baseline_valid);
    assert(session_tracker_update(&tracker, 0, 1000) ==
           SESSION_TRACKER_BASELINE);
    assert(session_tracker_update(&tracker, 0, 2000) ==
           SESSION_TRACKER_IGNORED);
    assert(session_tracker_update(&tracker, 1, 1012) ==
           SESSION_TRACKER_INCREASE);
    assert(session_tracker_get_litres(&tracker) == 12);
    assert(session_tracker_update(&tracker, 2, 0) ==
           SESSION_TRACKER_COUNTER_RESET);
    assert(session_tracker_get_litres(&tracker) == 12);
    assert(session_tracker_update(&tracker, 3, 2) == SESSION_TRACKER_INCREASE);
    assert(session_tracker_get_litres(&tracker) == 14);
    assert(session_tracker_update(&tracker, 4, -1) == SESSION_TRACKER_IGNORED);
    assert(session_tracker_update(&tracker, 4, INFINITY) ==
           SESSION_TRACKER_IGNORED);
    assert(session_tracker_update(&tracker, 4, 1.0e13) ==
           SESSION_TRACKER_IGNORED);
    assert(session_tracker_get_litres(&tracker) == 14 && tracker.sequence == 3);
    assert(session_tracker_update(&tracker, UINT32_MAX, 3) ==
           SESSION_TRACKER_INCREASE);
    assert(session_tracker_update(&tracker, 0, 4) == SESSION_TRACKER_INCREASE);
    session_tracker_reset(&tracker);
    assert(!tracker.baseline_valid &&
           session_tracker_get_litres(&tracker) == 0);
    assert(session_tracker_update(&tracker, 1, 1) == SESSION_TRACKER_BASELINE);
    for (unsigned i = 1; i <= 10; ++i) {
        (void)session_tracker_update(&tracker, i + 1, 1.0 + i * 0.0001);
    }
    assert(tracker.consumed_litres > 0.0005);
    assert(session_tracker_get_litres(&tracker) == 0);
    assert(session_tracker_update(NULL, 0, 0) == SESSION_TRACKER_IGNORED);
    assert(session_tracker_get_litres(NULL) == 0);

    /* Fractions in a large cumulative reading must survive subtraction. */
    session_tracker_reset(&tracker);
    assert(session_tracker_update(&tracker, 1, 207501.007) ==
           SESSION_TRACKER_BASELINE);
    assert(session_tracker_update(&tracker, 2, 207513.499) ==
           SESSION_TRACKER_INCREASE);
    assert(session_tracker_get_litres(&tracker) == 12);
    assert(session_tracker_update(&tracker, 3, 207513.507) ==
           SESSION_TRACKER_INCREASE);
    assert(session_tracker_get_litres(&tracker) == 13);

    /* Many small deltas must reach the same result as one combined delta. */
    session_tracker_reset(&tracker);
    assert(session_tracker_update(&tracker, 1, 1000.0) ==
           SESSION_TRACKER_BASELINE);
    for (uint32_t i = 1; i <= 100; ++i) {
        assert(session_tracker_update(&tracker, i + 1, 1000.0 + i * 0.01) ==
               SESSION_TRACKER_INCREASE);
    }
    assert(session_tracker_get_litres(&tracker) == 1);

    /* A counter reset preserves fractions already consumed. */
    session_tracker_reset(&tracker);
    assert(session_tracker_update(&tracker, 1, 1000) ==
           SESSION_TRACKER_BASELINE);
    assert(session_tracker_update(&tracker, 2, 1000.25) ==
           SESSION_TRACKER_INCREASE);
    assert(session_tracker_get_litres(&tracker) == 0);
    assert(session_tracker_update(&tracker, 3, 0) ==
           SESSION_TRACKER_COUNTER_RESET);
    assert(session_tracker_update(&tracker, 4, 0.25) ==
           SESSION_TRACKER_INCREASE);
    assert(session_tracker_get_litres(&tracker) == 1);

    session_tracker_reset(&tracker);
    assert(session_tracker_update(&tracker, 1, 0) == SESSION_TRACKER_BASELINE);
    assert(session_tracker_update(&tracker, 2, 1.0e12) ==
           SESSION_TRACKER_INCREASE);
    assert(session_tracker_get_litres(&tracker) == UINT32_MAX);
    puts("Session tracker checks passed");
    return 0;
}
