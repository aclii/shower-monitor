# Shower Monitor

Shower Monitor provides a reminder of water consumption when installing a
dedicated meter on a shower or tap is impractical or impossible. It combines
readings from an existing water meter with local sound detection to estimate
water use during a shower or bath and give audible reminders as usage increases.

The battery-powered device runs on the
[Waveshare ESP32-S3-ePaper-1.54 V2, non-touch](https://docs.waveshare.com/ESP32-S3-ePaper-1.54)
board. It receives cumulative water-meter readings over MQTT and integrates
with Home Assistant.

The e-paper dashboard shows the live session total and retains the last result
during standby. A light sensor and the ESP32-S3 ULP coprocessor gate sound
checks while the main CPU sleeps.

## Features

- On-device WATER / NO WATER training, **with no raw audio stored or uploaded**.
- Two-button menu, sound and sensor diagnostics, and blocked-standby messages.
- Local web portal for Wi-Fi, MQTT, calibration, timing, beeps, and firmware updates.
- Light and dark themes for the display and portal.
- Home Assistant discovery for completed-session volume, duration, temperature,
  humidity, battery percentage, and Wi-Fi signal.
- RTC timekeeping, network time synchronization, and selectable display time zone.

## Interface preview

The local web portal provides an overview and configuration pages in light and
dark themes. Select either image for a larger view.

| Light theme | Dark theme |
| --- | --- |
| [<img src="docs/assets/light-theme-web-ui.png" alt="Shower Monitor web portal overview in the light theme" width="360">](docs/assets/light-theme-web-ui.png) | [<img src="docs/assets/dark-theme-web-ui.png" alt="Shower Monitor web portal overview in the dark theme" width="360">](docs/assets/dark-theme-web-ui.png) |

See the [dashboard indicators](docs/setup.md#dashboard-and-device-menus),
[Settings menu](docs/setup.md#settings-menu), and
[web portal guide](docs/setup.md#portal-settings-and-defaults).

## Hardware

The setup requires an additional
[TEMT6000 light sensor module](https://www.amazon.co.uk/dp/B08SM32DJL),
which is not included with the Waveshare board. Audio reminders use the board's
speaker connection.
See the [hardware reference](docs/hardware.md) for wiring, buses, and power controls.

## Enclosure and assembly

The custom enclosure's printable parts and assembly instructions will be available
on [Printables](https://www.printables.com/model/1934879-shower-monitor).

These completed builds show white and black enclosures with matching display
themes. Select either photo for a larger view.

| White enclosure / light theme | Black enclosure / dark theme |
| --- | --- |
| [<img src="docs/assets/light-theme-front-view.jpg" alt="Completed Shower Monitor in a white enclosure with the light display theme" width="300">](docs/assets/light-theme-front-view.jpg) | [<img src="docs/assets/dark-theme-front-view.jpg" alt="Completed Shower Monitor in a black enclosure with the dark display theme" width="300">](docs/assets/dark-theme-front-view.jpg) |

## Build and install

For ready-made firmware, follow the [browser flashing guide](docs/flashing.md).
Install over USB without ESP-IDF, then use the application image matching your
hardware for updates through the device's portal.

### Build from source

Install ESP-IDF v6.1 with ESP32-S3 tools and Node.js 24 LTS, then activate the
ESP-IDF environment. From the repository root:

```sh
npm ci --prefix web
idf.py set-target esp32s3
idf.py build
idf.py -p PORT -b 460800 flash monitor
```

Replace `PORT` with the board's serial port; exit the monitor with **Ctrl+]**.
The application image is **`build/firmware.bin`**. Use USB for the first
installation to install the partition table; later updates can use the portal.

[CI](.github/workflows/ci.yml) builds the portal and firmware, runs desktop/mobile
browser tests, source checks, and sanitizer host tests. Successful runs provide
application and initial USB images for stock and GPIO44-modified boards, plus
ELF/map files for debugging, as downloadable artifacts. All four binaries are
attached to each GitHub release after its checks pass; choose the matching files
in the [firmware selection table](docs/flashing.md#before-you-start).

**Flashing an initial USB image erases all previously stored settings and
calibrations.** Use the matching application image through the portal for normal updates.

## First use

1. Start the board. With no saved Wi-Fi credentials it opens recovery mode.
   Scan the displayed QR code or join the displayed Wi-Fi network. The captive
   portal should open automatically; if it does not, open `http://192.168.4.1/`
   in your browser.
2. Open **Connectivity** in the portal to save home Wi-Fi and MQTT meter settings.
3. In **Sensors → Room light**, capture the light-off and light-on thresholds
   with **Use current reading** at the installed position, then select
   **Save light settings**.
4. Press **PWR (ACTIVE MODE)** to leave recovery.
5. On the device, use **Settings → Sound profiles** to record a quiet baseline,
   running water, and ambient sounds, then train the classifier.
6. Select **Exit** to return to the dashboard, then press **PWR** to enter standby.

The portal remains available at `http://DEVICE_IP/` over home Wi-Fi while the
device is awake. Find the address on the device under **Settings → Device info**.
To reopen recovery, select **Settings → Power → Recovery** or hold **PWR during
reset**. See the [setup and operation guide](docs/setup.md) for calibration,
controls, defaults, and troubleshooting.

## Measurement limits

- If the bath or shower has no dedicated water meter, readings from a shared
  meter also include other water use during the detected session.
- Light sampling and the first received MQTT reading can delay the baseline,
  so early consumption can be missed.
- Results are rounded to whole litres. Meter update frequency and sound
  training affect the estimate.
- Battery percentage is estimated from voltage. Battery life and real-world
  classification error rates have not been characterized.

## Documentation

- [Browser installation and release updates](docs/flashing.md)
- [Setup, calibration, and operation](docs/setup.md)
- [Home Assistant and MQTT](docs/home-assistant-mqtt.md)
- [Hardware and wiring](docs/hardware.md)
- [Architecture and storage](docs/architecture.md)
- [Development and checks](CONTRIBUTING.md)

## License

Shower Monitor is available under the [MIT license](LICENSE). ESP-IDF and
third-party components retain their upstream licenses. See also the
[portal artwork notices](web/THIRD_PARTY_NOTICES.md).
