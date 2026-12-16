# Install firmware from your browser

Install a release over USB with [ESP Web Tool](https://esptool.spacehuhn.com/),
then use the device's portal for later updates. No ESP-IDF or command-line tools
are needed.

## Before you start

- Use a **Waveshare ESP32-S3-ePaper-1.54 V2, non-touch** board with 8 MB flash.
  Check the V2 marking; the V1 and touch models are not supported by this firmware.
- Use desktop **Chrome or Edge** and a USB data cable.
- Open this repository's **Releases** page and download the files below from the
  chosen release's **Assets**. The source-code ZIP is not installable firmware.

| Hardware | Initial USB installation | Portal update |
| --- | --- | --- |
| Unmodified board | `firmware-initial.bin` | `firmware.bin` |
| GPIO44 switched I2C pull-ups | `firmware-initial-switched-i2c.bin` | `firmware-switched-i2c.bin` |

Choose the row matching your hardware for both installation and later updates.
The `switched-i2c` images require the [GPIO44 pull-up modification](hardware.md#optional-switched-i2c-pull-ups).
Initial images include the bootloader and partition table. Each release includes
all four binaries, so browser installation can use any released version.

**Flashing either initial image erases all previously stored settings and
calibrations**, including when reinstalling or changing versions. Use the portal
update procedure below to keep them during normal upgrades, unless the release
notes say otherwise.

## Initial USB installation

1. Close serial monitors and other browser tabs connected to the board.
2. Start with the board unpowered: disconnect USB and any attached battery.
   Hold **BOOT**, connect USB to the computer, then release BOOT once the USB
   serial port appears. This enters the chip's download mode, as described in
   the [Waveshare FAQ](https://docs.waveshare.com/ESP32-S3-ePaper-1.54/FAQ).
3. Open [ESP Web Tool](https://esptool.spacehuhn.com/), click **Connect**, select
   the board's USB serial port, and allow access. Check that it detects **ESP32-S3**.
4. Click **Erase** and wait for it to finish. This removes the existing firmware,
   settings, and calibrations.
5. Add **one file**, the initial image for your hardware from the table above,
   and set its flash address to **`0x0`**.
6. Click **Program**. Keep USB connected until the tool reports completion.
7. Click **Disconnect**, then power-cycle the board with BOOT released. If a
   battery is connected, disconnect it as well as USB before reconnecting power.
8. The recovery screen should appear. Continue with
   [First use](../README.md#first-use) to configure Wi-Fi, MQTT, light thresholds,
   and sound detection.

The merged image contains the correct offsets for this project. Do not flash
an application-only image at `0x0` or substitute the generic app address shown
in other guides.

## Later updates over Wi-Fi

1. Download **`firmware.bin`** or **`firmware-switched-i2c.bin`**, matching your
   hardware, from the desired GitHub release. Read its release notes for any
   required setup changes.
2. Wake the device with **PWR** and open its portal over home Wi-Fi. Find the
   address under **Settings → Device info**. If home Wi-Fi is unavailable,
   select **Settings → Power → Recovery** and join the displayed network.
   On a phone, use Safari or Chrome because the automatic Wi-Fi setup window
   may not support file selection.
3. In **Device → Firmware update**, choose the matching application image and
   click **Install firmware**.
   Keep the device powered and the browser tab open until installation is confirmed.
4. Once the device has restarted, select **Reload portal** and check the new
   version in the portal or on the device under **Settings → Device info**.

The portal validates the image and installs it in the inactive OTA slot. Use
an application image here; both `firmware-initial...` files are only for USB installation. See
[Firmware updates](setup.md#firmware-updates) for update and rollback behavior.

## Troubleshooting

- **No port appears:** Check that the cable supports data, try another USB port,
  and repeat the BOOT/power-on sequence. On Linux, check serial-port permissions
  if access is denied.
- **Connection or write fails:** Close other serial connections. In the flasher's
  settings, use **115200 baud**, then reconnect and retry. The
  [flasher's guide](https://docs.spacehuhn.com/blog/espwebtool/) covers connection
  troubleshooting.
- **Programming completed but nothing starts:** Disconnect from the flasher and
  fully power-cycle with BOOT released. Confirm that you used the initial image
  for your hardware at `0x0`.
- **I2C timeouts on a modified board:** Install the `switched-i2c` variant.
  Stock firmware does not enable the GPIO44 pull-up supply.
- **Portal rejects an update:** Select the application image for your hardware
  from a Shower Monitor release, rather than an initial image or source-code ZIP.
