#pragma once

/** Configure automatic light sleep and create work locks once at startup.
 *  Failure is fatal because I2S operation depends on stable clocks.
 */
void active_power_init(void);
/** Acquire nested work locks; every call must have a matching release. */
void active_power_acquire(void);
/** Release one acquisition. Must run from task context. */
void active_power_release(void);
