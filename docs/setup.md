# Setup and operation

Start with [browser installation](flashing.md) or
[building from source](../README.md#build-from-source), and check the
[hardware wiring](hardware.md).

## Connect to the portal

With no saved Wi-Fi credentials, the device starts a protected setup access point.
The recovery screen shows its QR code, SSID, password, and
`http://192.168.4.1/`. If the phone does not open the portal automatically,
enter that HTTP address manually.

Open **Connectivity** in the portal. Save **Home Wi-Fi** credentials, then
configure the broker and cumulative meter in **Home Assistant** as described in
the [MQTT guide](home-assistant-mqtt.md). A Home Assistant entity ID is not
necessarily the meter's MQTT state topic.

Saved Wi-Fi fields show **Saved; leave blank to keep**. Enter only the values
you want to change. Select **Clear saved password (open network)** when removing
the password.

Press **PWR (ACTIVE MODE)** to leave recovery and close the setup AP and captive
DNS. The portal stays available over home Wi-Fi at the address shown on the device
under **Settings → Device info**, but is unavailable during deep sleep.

To reopen recovery without erasing settings, select **Settings → Power → Recovery**
or hold **PWR during reset**.

The portal uses HTTP without application authentication, and MQTT uses plain
TCP. These interfaces are intended for a trusted local network.

## Light calibration

1. Open **Sensors → Room light** in the portal with the device in its installed
   position. Turn the room lights off and select **Use current reading** under
   **Light-off threshold**.
2. Turn the lights on and capture the **Light-on threshold**. Both readings can
   also be entered manually.
3. Select **Save light settings** to save the thresholds, hysteresis, and
   sampling interval. Changes apply the next time standby starts.

The two endpoints must differ; either ADC polarity is supported. Hysteresis is
a percentage of the calibrated span on either side of its midpoint. The ULP
briefly powers the divider for each sample and wakes the main CPU for sound
checks at the sampling interval while the room is lit.

## Sound calibration

From the active dashboard, press **BOOT** to open Settings, then select
**Sound profiles**:

1. Choose **Quiet room recording** and press PWR to record the room without
   talking or running water.
2. Choose **Running water recording** and record the shower or bath running.
   Record at different flow rates to capture a representative range of water sounds.
3. Choose **Ambient recording** and record sounds other than the shower or bath,
   such as a sliding door, a toothbrush, doors or drawers opening and closing,
   and a toilet flushing.
4. Choose **Train classifier** to train and save the model.

Record at the final device location. Each five-second class recording can add
up to five one-second examples; training requires at least five valid examples
per class. Storage holds 50 examples per class (ten full recordings), with newer
examples replacing the oldest. Adding examples requires retraining. The quiet
baseline sets the noise gate; it is separate from the ambient class.

Use **Settings → Testing → Sound classifier → Run once** or **Periodic test**
to check water and non-water conditions. Run once captures two seconds;
periodic testing uses one-second captures every ten seconds. Training reports
balanced accuracy when enough recordings exist for held-out validation; this
does not measure real-use accuracy.

## Dashboard and device menus

The example below shows an active water session in the dark theme, rendered
from the device's LVGL layout and fonts. It is shown at its native 200 × 200
resolution; select it for a 2× view.

[<img src="assets/dark-theme-main-screen-active-mode.png" alt="Dark-theme active-session dashboard showing 3 litres over 00:46, full Wi-Fi and battery bars, session-ending indicators, and button actions" width="200">](assets/dark-theme-main-screen-active-mode-2x.png)

| Element | Meaning |
| --- | --- |
| Wi-Fi bars | Home Wi-Fi signal strength; empty when disconnected |
| Left arrows (`<<<<`) | Remaining consecutive quiet/no-water checks before the session ends; a water match restores them |
| Session symbol | Triangle: session active; square: no active session |
| Right arrows (`>>>>`) | Remaining time before the no-meter-increase timeout; a meter increase restores them |
| Battery bars | Estimated battery level from measured voltage |
| Session heading and time | **CURRENT SESSION** with elapsed minutes and seconds while running; **LAST SESSION** with completion date/time and duration afterward |
| Large litres value | Current session consumption, or the last saved result when idle; `-` means no valid meter baseline or saved result |
| Footer | Actions for PWR (power symbol) and BOOT (gear symbol) |

The arrows shrink from four to one in approximate quarter steps. Either side
reaching zero ends the session at the next applicable check. Both indicators
are hidden when no session is active. The last result stays visible in standby.

### Settings menu

From the dashboard, press **BOOT** to open Settings. Press **BOOT** to move
to the next item and **PWR** to select it. **Back** returns to the parent menu.

```text
Settings
├── Sound profiles
│   ├── Quiet room recording
│   ├── Running water recording
│   ├── Ambient recording
│   ├── Train classifier
│   ├── Reset profiles
│   └── Back
├── Testing
│   ├── Light sensor
│   ├── Sound classifier
│   │   ├── Run once
│   │   ├── Periodic test
│   │   └── Back
│   ├── Beep
│   └── Back
├── Device info
├── Power
│   ├── Recovery
│   ├── Reboot
│   ├── Shutdown
│   └── Back
└── Exit
```

**Reset profiles** asks for confirmation, then clears the quiet baseline,
recorded examples, and trained classifier. **Device info** shows firmware,
clock, battery, room conditions, Wi-Fi, MQTT, and meter details.
**Exit** returns to the dashboard.

**Settings → Power** offers three actions. Each ends any active session and
saves the result if a meter baseline is available.

- **Recovery** restarts directly into Wi-Fi setup for this boot only.
- **Reboot** starts the five-second restart countdown.
- **Shutdown** switches off battery power without requiring calibration.
  With USB connected, the device sleeps until you press **PWR**. Room light
  cannot wake it. The e-paper shows **POWERED OFF** until the next startup.

## Controls and session behavior

| View | PWR | BOOT |
| --- | --- | --- |
| Recovery | Enter active mode | Ignored |
| Dashboard | Enter standby; finish an active session first | Open Settings |
| Menu | Select the highlighted item | Move to the next item |
| Detail or recording page | Follow the footer action | Follow the footer action / return |
| Standby or power error | Return to the previous view | Open Settings |
| Standby | Wake and stay awake | Does not wake the device |
| Powered off | Turn on | No effect |

Hold PWR for five seconds to start the reboot countdown. To enter recovery
afterward, hold PWR as the device restarts.

> [!IMPORTANT]
> Manual standby requires light calibration, a quiet baseline, a trained classifier,
> and MQTT meter configuration. If a prerequisite or operation fails, the screen
> explains what to fix.

In standby, a light-triggered wake captures one second of audio. A water match
starts a session; otherwise the device returns to sleep. A session ends when
**either** the configured consecutive quiet/no-water checks are reached **or**
the meter has not increased for the configured timeout. PWR can also finish it.
A result with a valid meter baseline is saved and the device returns to standby.

While Settings is open, session sound checks and automatic completion pause;
meter accounting and volume reminders continue. Timing changes apply at the
next session.

## Portal settings and defaults

The portal's menu follows this order:

| Page | Contents |
| --- | --- |
| Overview | Home Wi-Fi and MQTT status, battery percentage, room-light state, and last water session |
| Device | Location, time zone, UI theme, and firmware update |
| Connectivity | Home Wi-Fi, MQTT broker, meter input, session output topic, and Home Assistant device name |
| Sensors | Battery and light readings, calibration, light hysteresis, and light sampling interval |
| Water session | Meter and sound check intervals, session-ending conditions, reminders, and chimes |

**Overview** is under Monitor; the remaining pages are under Configuration.
Set **Device → Location** before choosing a suggested MQTT session topic in
**Connectivity**. Give each monitor a distinct location and session topic when
using multiple devices. See the [portal theme previews](../README.md#interface-preview).

Open **Device** to set an optional location, local time zone, and UI theme. A
location such as **Ground floor** identifies the portal as **Shower Monitor
[Ground floor]** and makes the default Home Assistant name **Shower Monitor -
Ground floor**. An explicit Home Assistant name overrides this default and also
sets the network hostname. Clearing the location restores the product name.
The location accepts up to 30 UTF-8 bytes; accented letters can use multiple bytes.
Network hostnames use lowercase ASCII letters, digits, and hyphens, with a
32-character limit. Reconnect Wi-Fi or restart to advertise a changed network name.

Open **Water session** in the portal for timing, periodic checks, and water-use
sounds. **Timing and checks** controls the meter update interval, sound checks,
and both automatic session-ending conditions. A blank timing field uses the
default shown in grey; saved timing changes apply to the next water session.

In **Water-use sounds**, set the reminder interval in litres, beeps per alert,
and volume. Zero litres disables volume reminders; zero volume silences both
reminders and chimes. Start and end chimes can be enabled independently.

The time zone follows
the selected region's daylight saving rules. Light and dark themes apply to
both the display and portal when saved.

These are firmware defaults for missing settings; saved NVS values take precedence.
The current definitions are in [light_sensor.h](../main/light_sensor.h),
[session_timing_config.h](../main/session_timing_config.h),
[beep_config.c](../main/beep_config.c), [timezone_config.c](../main/timezone_config.c),
and [ui_theme_config.c](../main/ui_theme_config.c).

| Setting | Default | Range / behavior |
| --- | --- | --- |
| Light sampling interval | 30 s | 10–3600 s |
| Light hysteresis | 15% | 5–50% |
| Meter update interval | 15 s | 1–60 s; samples the meter and updates the session screen |
| Session sound-check interval | 15 s | 2–60 s |
| Consecutive quiet/no-water checks | 4 | 1–10 |
| No-meter-increase timeout | 60 s | 10–3600 s |
| Volume reminder | Every 10 L | 0 disables reminders |
| Reminder count / volume | 2 / 80% | 1–5 / 0–100% |
| Session start / end chimes | Enabled / enabled | Independently switchable |
| UI theme | Light | Light or dark; applies to display and portal immediately |
| Display time zone | United Kingdom | Select in portal; RTC and system time stay in UTC |

Set the meter timeout longer than the publisher's normal update interval.
The first reading establishes the session baseline immediately; subsequent
checks use the latest cached reading at the meter update interval. The session
screen updates on both meter and sound checks, including when the reading is
unchanged or missing. Checks follow their configured cadence from session start;
capturing the baseline does not shift them or refresh the screen. Coincident
checks share one update. The portal still shows live readings. Meter-idle
completion is evaluated at meter checks, so it can be delayed by up to one
interval. A final reading is included when the session ends. Wi-Fi reception
uses a separate listen interval; incoming MQTT traffic is unaffected.

## Battery calibration

In the portal's **Sensors → Battery** section, compare the voltage with a
multimeter across the battery connector. Keep the USB/charging and load
conditions the same and take the readings close together. Enter the measured
voltage in millivolts and select **Calibrate battery**; a fresh ADC measurement
determines and saves the gain.

The accepted input is 2500–5000 mV, with gain limited to 0.8–1.2.
**Reset calibration** restores gain 1.0. The firmware applies the gain after
ESP-IDF ADC calibration and the board's fixed ×2 divider correction.
Percentage uses a generic single-cell Li-ion voltage curve; charging and load
can affect it.

## Firmware updates

Upload the application image matching your hardware in the portal's
**Device → Firmware update** section while the device is awake. Use
`firmware.bin` for an unmodified board or `firmware-switched-i2c.bin` for the
GPIO44 pull-up modification; see [firmware selection](flashing.md#before-you-start).
For a local build, use `build/firmware.bin` with the matching hardware configuration.
On a phone, open the portal directly in Safari, Chrome, or another full browser;
the automatic Wi-Fi setup window may not support the file picker.
Use the application image here; the merged `firmware-initial...` images are for
[initial USB installation](flashing.md#initial-usb-installation).
Flashing the initial image erases all previously stored settings and calibrations.

Portal updates are written to the inactive OTA slot and checked
before boot selection. The image must fit the OTA partition and match the running
application identifier. The device restarts after a successful upload.
Keep it powered and the browser tab open until installation is confirmed,
then select **Reload portal** once the device has restarted.
Rollback is enabled; the new image is accepted after its startup checks pass.

## Troubleshooting

- **Portal unavailable:** Wake with PWR, check the station IP, or reopen recovery.
  Saved-network connection failures do not automatically open the setup AP.
- **Standby blocked:** Follow the displayed light, sound, or MQTT setup message.
- **No meter value or session total:** Check broker, subscription, payload units,
  and reading age in the portal. Without a baseline, no new result is saved.
- **Session ends early:** Check the quiet classification and meter publish cadence
  against the two independent exit conditions.
- **Wrong local time:** Select the time zone and allow network time synchronization.
