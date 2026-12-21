# Changelog

## v1.0.1

### Power menu

**Settings → Power** replaces the Reboot / Recovery instructions with three
actions. Each ends any active water session and saves the result if a starting
meter reading is available.

- **Recovery** restarts into Wi-Fi setup once and keeps your saved settings.
- **Reboot** starts a five-second restart countdown.
- **Shutdown** turns off battery power without requiring calibration. With USB
  connected, the device sleeps until you press **PWR**. Room light cannot wake it.

### Wake-up fixes

- The battery latch now stays high through standby and wake-up, preventing a
  brief interruption that could switch off a battery-powered device.
- Boards with switched I2C pull-ups now precharge the audio supply for 100 ms
  before turning it on, then wait 100 ms before using I2C. This reduces the
  risk of brownouts when room light wakes the device for a sound check.

### Hardware documentation

- Added [PCBWay ordering details and assembly photos](https://github.com/aclii/shower-monitor/blob/main/docs/hardware.md#manufactured-adapter-board)
  for the light sensor and switched I2C pull-up adapter.
- Confirmed that the **802535 (800 mAh)** battery fits the enclosure.

### Upgrading from v1.0.0

Open **Device → Firmware update** in the web portal to keep your settings and
calibrations. Choose `firmware.bin` for an unmodified board or
`firmware-switched-i2c.bin` for a board with GPIO44-powered I2C pull-ups.

**Flashing either initial USB image erases all saved settings and calibrations.**
