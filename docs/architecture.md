# Architecture

## Ownership and execution

The application task in [main.c](../main/main.c) owns startup policy, buttons,
session scheduling, mode changes, and shutdown.
Blocking display, audio, and shared-rail operations run serially on this task.

MQTT, Wi-Fi, SNTP, and HTTP run in their own service contexts. Callbacks update
protected state or notify the application task; they do not render LVGL or
capture audio. Configuration modules initialize before HTTP starts, use mutexes,
and notify readers only after successful persistence. The ULP light monitor
runs independently during standby.

Public headers define initialization order, task context, blocking behavior,
ownership, and failure semantics.

| Area | Modules and responsibilities |
| --- | --- |
| Application | `main`: orchestration; `app_menu`: navigation and diagnostic scheduling |
| Sound | `sound_controller`: calibration, recording, training, detection; `sound_signature`: DSP and classifier |
| Audio | `audio_service`: power GPIO, ES8311/I2S lifetime, capture, playback, buffer cleanup |
| Display | `display_service`: panel handles, initial screen, reboot timing; `ui_display`: LVGL views and refresh lifecycle |
| Panel driver | `ssd1681_waveshare`: LUT loading, border/inversion settings, full/partial updates |
| Session data | `session_schedule`: periodic deadlines; `session_tracker`: cumulative-meter arithmetic; `last_session`: saved completed result |
| Network | `wifi_setup`: AP/station; `water_meter`: MQTT input, session output/discovery; `config_web`: HTTP settings and OTA; `portal_frontend`: embedded frontend assets and bootstrap metadata |
| Settings | `device_config`, `beep_config`, `session_timing_config`, `timezone_config`, `ui_theme_config`: validation and cached state |
| Peripherals | `board_i2c`: bus/address ownership; `adc1_reader`: shared ADC1; `battery_monitor`, `light_sensor`, `shtc3_sensor`: measurements |
| Clock and information | `clock_service`: UTC RTC/SNTP and display formatting; `device_info`: caller-owned diagnostic snapshots |
| Power | `active_power`: nested work locks and automatic light sleep; `low_power`: latch, GPIO holds, ULP and deep sleep |

## Operating flow

```mermaid
flowchart TD
    Recovery[Recovery AP and portal] -->|PWR: ACTIVE MODE| Awake[Awake dashboard]
    Awake -->|PWR and prerequisites ready| Standby[Deep sleep with ULP light sampling]
    Standby -->|PWR| Awake
    Standby -->|Light on| Check[Main CPU captures one second of audio]
    Check -->|No water or capture failure| Standby
    Check -->|Water detected| Session[MQTT session tracking]
    Session -->|Quiet limit OR meter-idle timeout OR PWR| Finish[Save result and publish summary]
    Finish --> Standby
```

Startup opens recovery when Wi-Fi credentials are absent, PWR is held
during reset, or the user selects **Settings → Power → Recovery**. The menu request
is stored in RTC memory, accepted only after a software reset and cleared
on every boot. PWR leaves recovery without requiring completed calibration;
BOOT is ignored until active mode. The AP and captive DNS stop on exit;
HTTP remains available over home Wi-Fi while awake.
Manual standby checks light calibration, sound readiness, and meter configuration.
An error page remains visible until dismissed or Settings is opened.

The ULP powers the light divider only while sampling, averages the ADC readings,
and applies stateful hysteresis derived from calibrated endpoints. While light
remains on, each timer sample can wake the CPU for classification. A non-water
wake re-arms the ULP without starting Wi-Fi or refreshing the display.
PWR wakes directly into interactive operation.

Session timing is snapshotted at session start. Quiet checks are consecutive;
water matches or capture failures reset their count. Either the quiet limit or
the no-meter-increase timeout ends the session. Menu activity pauses sound checks
and automatic completion, while meter accounting and reminders continue.
MQTT notifies the application for the initial meter baseline, then only updates
its cached reading. Baseline capture does not refresh the screen or move either
deadline. `session_schedule` anchors meter and sound checks to session start,
skips missed periods, and ignores unrelated wakeups. Each check requests a
dashboard update even if the reading is unchanged or missing; coincident checks
share one update. Meter checks sample the latest cumulative reading, coalescing
intermediate messages. Meter-idle completion is checked after sampling and may
be delayed by one interval. Session completion samples once more before saving.
Only results with a valid baseline replace the saved session.
[Setup](setup.md) lists the current defaults and ranges.

## Sound and measurement model

The ES8311 supplies 16 kHz PCM over I2S. Five-second calibration captures produce
five one-second feature vectors. The classifier uses 20 features including RMS,
six spectral-band means and variations, flatness, zero crossings, flux, and
spectral shape. It is a locally trained logistic model with a quiet-baseline
noise gate. Up to 50 examples per class are retained; at least five per class
are required. Training uses whole-recording holdouts when enough takes exist.
Raw audio is never saved to flash or uploaded. Application-owned PCM and FFT
buffers are erased with `explicit_bzero` after processing, and PCM cleanup also
runs on capture failure. This prevents the compiler from removing these writes.
Private I2S DMA allocations are released by the ESP-IDF driver without an explicit
wipe.

`session_tracker` preserves fractional cumulative litres in `double` for
subtraction, deduplicates reading sequences, and rebases after a counter decrease.
Outputs, beeps, saved results, and MQTT summaries use `uint32_t` whole litres,
rounded to nearest with halves rounded up and saturated at `UINT32_MAX`.
This avoids discarding small meter increments without claiming sub-litre
precision in the displayed result.

The hardware RTC and system clock stay in UTC. A valid RTC seeds system time
at boot; SNTP synchronizes it and updates the RTC when the network is available.
The selected time zone affects display formatting only.

## Display and theme

All screens, including recovery QR and reboot countdown, use LVGL 8.3 and one
refresh path. Full updates send the same packed 5000-byte image to both SSD1681
RAM planes. Partial updates use the fast waveform with two passes. BUSY
completion is awaited before sleep or power-off; a timeout leaves power on.
Keeping the controller awake is a power policy, independent of image contents.

The tracked `ssd1681_waveshare` loader writes 153 LUT bytes to `0x32` and
the trailing settings to `0x3F`, `0x03`, `0x04`, and `0x2C`.
The end option belongs in `0x3F`; the managed component's loader writes it to
the wrong register, so the project owns this sequence and propagates SPI failures.

| Theme | RAM inversion (`0x21`) | Full-refresh border (`0x3C`) |
| --- | --- | --- |
| Light | BW inverse, `0x08` | LUT1, `0x01` |
| Dark | RW inverse, `0x80` | Fixed VSH1, `0x50` |

Partial refreshes select a high-impedance border (`0xC0`). Fixed VSH1 produces
a solid black border after one full refresh on the target panel. The control
bits are documented in the [SSD1681 datasheet](https://cdn-learn.adafruit.com/assets/assets/000/099/573/original/SSD1681.pdf).

Saving a theme notifies the application task, which fully refreshes the current
view. The recovery QR palette compensates for inversion to retain black modules
and a white quiet zone. The portal embeds the saved theme in its initial HTML
and uses CSS variables for its colors.

## Persistence

| NVS namespace | Contents |
| --- | --- |
| `settings_v1` | Scalar keys `beep`, `timing`, `light`, `battery_gain`, `timezone`, `ui_theme`; fixed-size `location` record |
| `session_v1` | `record`: 16-byte blob with 64-bit UTC epoch, 32-bit litres, 32-bit duration seconds |
| `sound` | Versioned `calibration` blob and `balanced_acc` validation result |
| `network` | Wi-Fi SSID/password and beacon timing cache |
| `water_meter` | Broker/topic settings, credentials, and latest `session_state` JSON |

Small settings use explicit bit packing and range checks. Independent keys avoid
rewriting unrelated settings; identical scalar values skip the write.
`settings_store` centralizes NVS handles, size checks, and commits for scalar
settings and fixed records. Cached settings and last-session output change only
after the commit succeeds.
An absent light record means calibration is incomplete; malformed or
incompatible records are rejected or replaced with defaults by their owner.
Sound capture/training save failures retain RAM edits for retry.

Change the namespace or record version before changing an incompatible layout.
The exact encodings and validation rules live in the owning source modules.

## Power and network constraints

Hold GPIO17 (BAT_Control) high from startup through sleep and wake. Releasing
the hold on wake produced a brief low pulse even with the output preloaded high.
The [Power submenu](setup.md#settings-menu) offers Recovery, Reboot, and
Shutdown. These actions stop the web portal and finish any active session before
restarting or shutting down. Shutdown updates the e-paper, waits for PWR
release and calls `low_power_release_battery_latch()`. If USB still supplies
power, the CPU enters deep sleep with only PWR wake enabled.

The application task serializes peripheral power changes and shared I2C
operations. Audio work holds power-management locks. Station Wi-Fi uses modem
power saving. Recovery holds an awake lock to keep its AP responsive.

### Audio power

Before probing I2C devices, `audio_service` drives GPIO42 high to keep Q6 off
and enables the I2C pull-ups. On modified boards, it waits 100 ms for the
pull-ups to partially charge the codec supply through SDA and SCL, then turns
Q6 on and waits another 100 ms before bus traffic. Stock boards retain the
20 ms off and 50 ms settling delays. GPIO42 stays driven during automatic
light sleep so that waking cannot switch Q6 on a second time.

In tests with GPIO42 at minimum drive strength, increasing precharge from
20 ms to 100 ms raised the measured 3.3 V rail minimum from 2.4 V to 2.6 V
at audio startup. That build completed 29 hours of 30-second wake cycles
without a brownout. The current firmware uses the default drive strength.
This is a board-specific workaround. The dip still falls below the
[ESP32-S3-PICO-1 recommended 3.0 V minimum](https://documentation.espressif.com/esp32-s3-pico-1_datasheet_en.pdf#page=17),
and the [ES8311 datasheet](https://dl.espressif.com/dl/schematics/Audio_ES8311.pdf#page=8)
limits digital inputs to PVDD + 0.3 V without specifying an allowable
injection current during precharge.

On unmodified boards, `audio_service` holds the I2S WS pin (GPIO38) high through
sleep when audio is off. On two Waveshare V2 boards, retaining this state reduced
measured deep-sleep current from about 1.0 mA to 0.6 mA, including before the
first audio capture. Driving WS high without a hold did not help: ESP-IDF isolates unheld
digital GPIOs when preparing deep sleep. Capture and playback release the hold
before using I2S and restore it during cleanup, including on failure.
Disabling the codec's BCLK/LRCK pull-ups through register `0x45`, bit 0, with
readback verified before rail shutdown, also left standby current at about
1.0 mA without the WS hold. The underlying electrical cause of the extra
current has not been established.

With [switched I2C pull-ups](hardware.md#optional-switched-i2c-pull-ups),
`board_i2c` powers the external resistors from GPIO44 and disables internal
pull-ups. Standby preparation holds GPIO44 low after the last transfer,
pulling SDA/SCL to ground. Audio shutdown holds MCLK, BCLK, WS, and DOUT low
to avoid supplying the codec through I2S. `low_power` enables global GPIO
deep-sleep hold. Audio startup releases the individual audio pin holds.

### Network services

The HTTP server allows six clients and purges the least recently used connection
when full. Its three internal sockets plus those clients share the configured
16-socket lwIP pool with DNS and MQTT. Keep this budget aligned with
`start_http_server()` and `sdkconfig.defaults`.

The Svelte frontend in `web/` supplies Overview, Connectivity, Sensors, Water session,
and Device at `/`. Overview contains
four status summaries and the last water session. Connectivity owns Wi-Fi,
MQTT and meter details, while Sensors owns battery and light readings,
calibration, hysteresis, and the standby light-check interval. Water session owns
meter and sound check timing, automatic session completion, volume reminders,
and start/end chimes. Device owns location, time zone, UI theme, and firmware updates.
`device_config` stores a 31-byte location record under `settings_v1/location`.
The optional location labels the portal and supplies the default Home Assistant
name; an explicit Home Assistant name takes precedence. The same name supplies
the station DHCP hostname through one shared formatter. A location save refreshes
MQTT discovery without reconnecting or clearing readings, and updates the station
hostname for its next Wi-Fi connection. MAC-based discovery IDs remain stable.
Time-zone choices come from the firmware's zone table. Timing placeholders come
from the firmware's defaults; clearing a timing field restores its default when
saved. Vite produces
local JavaScript and CSS, served directly from flash with gzip encoding. CMake
embeds these and three HTML fragments; the server inserts the saved theme and
running image's metadata before sending the page. Assets travel with each firmware image.
The browser polls connections every five seconds while visible, and battery
and light readings on Overview and Sensors. Polling never replaces form drafts;
drafts and selected firmware survive navigation between portal pages.
During firmware installation, status polling pauses and settings controls are disabled.
The upload sends the raw application image and distinguishes bytes transferred
from a confirmed installation; after confirmation, the portal can be reloaded
once the device has restarted.
Overview also reads `/api/session/last` after the live-status batch, keeping
concurrent requests within the HTTP server's socket budget. It shows the last
saved session's completion time in the device's configured time zone, duration,
and consumption, with unavailable fields kept separate from an absent record.
Light readings also carry an On/Off state using the calibrated midpoint and
the standby hysteresis boundaries. The sensor service retains this state between
successful readings and resets it when calibration changes; uncalibrated readings
report no state. The portal displays meter volumes rounded to whole litres while
session calculations retain the source precision.
The build caps embedded frontend assets at 100 KiB.

The factory image and two OTA slots are defined in [partitions.csv](../partitions.csv).
The portal writes the inactive OTA slot; rollback remains enabled until startup
marks the new image valid. Checks and development conventions are in
[Contributing](../CONTRIBUTING.md).
