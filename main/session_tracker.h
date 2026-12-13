#pragma once

#include <stdbool.h>
#include <stdint.h>

/** Application-owned state; no allocation, I/O, or background tasks. */
typedef struct {
    bool baseline_valid;
    uint32_t sequence;
    double baseline_litres;
    double last_meter_litres;
    double consumed_litres; /* Preserve fractions until producing a result. */
} session_tracker_t;

typedef enum {
    SESSION_TRACKER_IGNORED,
    SESSION_TRACKER_BASELINE,
    SESSION_TRACKER_INCREASE,
    SESSION_TRACKER_COUNTER_RESET,
} session_tracker_event_t;

/** Reset the session before accepting its first cumulative meter reading. */
void session_tracker_reset(session_tracker_t *tracker);
/** Accept a new sequence and cumulative litres in [0, 1e12]. Duplicate
 * sequences and invalid values are ignored. A counter decrease re-establishes
 * the baseline while preserving consumed litres, so subsequent readings cannot
 * go negative. The caller owns scheduling, beeps, and persistence.
 */
session_tracker_event_t session_tracker_update(session_tracker_t *tracker,
                                               uint32_t sequence,
                                               double total_litres);

/** Consumed whole litres, rounded to nearest with halves rounded up.
 *  Use for display, reminders, persistence, and session reporting. Returns zero
 *  before a baseline is available; saturates at UINT32_MAX.
 */
uint32_t session_tracker_get_litres(const session_tracker_t *tracker);
