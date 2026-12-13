#include "session_tracker.h"

#include <math.h>
#include <stddef.h>

#define METER_RESOLUTION_LITRES 0.0005
#define METER_MAX_LITRES 1.0e12

void session_tracker_reset(session_tracker_t *tracker)
{
    if (tracker != NULL) {
        *tracker = (session_tracker_t){0};
    }
}

session_tracker_event_t session_tracker_update(session_tracker_t *tracker,
                                               uint32_t sequence,
                                               double total_litres)
{
    if (tracker == NULL || !isfinite(total_litres) || total_litres < 0.0 ||
        total_litres > METER_MAX_LITRES ||
        (tracker->baseline_valid && tracker->sequence == sequence)) {
        return SESSION_TRACKER_IGNORED;
    }
    tracker->sequence = sequence;
    if (!tracker->baseline_valid) {
        tracker->baseline_valid = true;
        tracker->baseline_litres = total_litres;
        tracker->last_meter_litres = total_litres;
        return SESSION_TRACKER_BASELINE;
    }
    if (total_litres + METER_RESOLUTION_LITRES < tracker->last_meter_litres) {
        tracker->baseline_litres = total_litres - tracker->consumed_litres;
        tracker->last_meter_litres = total_litres;
        return SESSION_TRACKER_COUNTER_RESET;
    }
    if (total_litres > tracker->last_meter_litres + METER_RESOLUTION_LITRES) {
        tracker->last_meter_litres = total_litres;
        tracker->consumed_litres = fmax(
            tracker->consumed_litres, total_litres - tracker->baseline_litres);
        return SESSION_TRACKER_INCREASE;
    }
    /* Compare against the last significant value so repeated sub-resolution
     * updates eventually accumulate instead of continually moving the target.
     */
    return SESSION_TRACKER_IGNORED;
}

uint32_t session_tracker_get_litres(const session_tracker_t *tracker)
{
    if (tracker == NULL || !tracker->baseline_valid ||
        !isfinite(tracker->consumed_litres) ||
        tracker->consumed_litres <= 0.0) {
        return 0U;
    }
    if (tracker->consumed_litres >= (double)UINT32_MAX) {
        return UINT32_MAX;
    }
    return (uint32_t)(tracker->consumed_litres + 0.5);
}
