#pragma once

#include <stddef.h>
#include <stdint.h>

#include "beep_config.h"
#include "driver/i2c_master.h"
#include "esp_err.h"
#include "sound_signature.h"

#define AUDIO_SERVICE_MAX_CAPTURE_MS 5000U

typedef enum {
    AUDIO_SOUND_WATER_BEEPS = 0,
    AUDIO_SOUND_SESSION_START,
    AUDIO_SOUND_SESSION_END,
} audio_sound_t;

/** Caller-owned features. The service's PCM sample buffer is securely erased.
 */
typedef struct {
    sound_features_t combined;
    sound_features_t windows[SOUND_CAPTURE_WINDOW_COUNT];
    size_t window_count;
} audio_capture_t;

/** Release the audio pin holds and cycle the rail, leaving it powered.
 *  Enables switched pull-ups before turning on the rail. Call on the
 *  application task after active_power_init() and keep the bus idle until
 *  this function returns. Then call board_i2c_init() before using the bus.
 *  Blocks through the startup delays and returns GPIO errors to the caller.
 */
esp_err_t audio_service_init_power(void);

/** Hold idle audio outputs and disable the rail after startup or audio work.
 *  Unmodified boards retain WS high to reduce standby current. With switched
 *  I2C pull-ups enabled, holds MCLK, BCLK, WS, and DOUT low to avoid supplying
 *  the codec through audio signals when the bus pull-up supply is off.
 *  Call on the application task after audio_service_init_power(), with capture,
 *  playback, and other rail users idle. Repeated calls are safe. The standby
 *  path must enable global GPIO deep-sleep hold to retain digital audio pins.
 *  Attempts rail shutdown even if pin setup fails; returns the first GPIO
 * error. Capture and playback release the hold and enable power before using
 * I2S, then restore this idle state during cleanup, including on failure.
 */
esp_err_t audio_service_power_down(void);

/** Register the shared I2C bus for ES8311 codec control and configuration.
 *  Audio samples use I2S0 during capture and playback.
 *  Call after audio_service_init_power() and board_i2c_init().
 *  Capture and playback block; serialize them on the application task with
 *  other users of the shared audio power rail.
 */
esp_err_t audio_service_init(i2c_master_bus_handle_t bus);
/** Capture 1..AUDIO_SERVICE_MAX_CAPTURE_MS of mono audio.
 *  Calls that start capture clear the previous output.
 *  Hardware failure clears window_count; invalid arguments leave output intact.
 *  The service owns I2S0 and the codec for the call and disables the rail on
 *  exit. Its PCM buffer is securely erased after each processed block and on
 *  failure. Calling before init returns ESP_ERR_INVALID_STATE without capture.
 */
esp_err_t audio_service_capture(uint32_t duration_ms, audio_capture_t *capture);
/** Play volume reminders or session chimes; powers down the rail on completion.
 *  Invalid arguments return ESP_ERR_INVALID_ARG; hardware failures ESP_FAIL.
 *  Calling before init returns ESP_ERR_INVALID_STATE.
 */
esp_err_t audio_service_play(const beep_config_t *config, audio_sound_t sound);

/** Number of retained windows for a capture duration, clamped to capacity. */
size_t audio_service_window_count(uint32_t duration_ms);
