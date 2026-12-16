# Hardware and wiring

Target: **Waveshare ESP32-S3-ePaper-1.54 V2, non-touch**, with an SSD1681
200×200 monochrome e-paper panel. The firmware uses ESP32-S3 ULP RISC-V,
8 MB flash, and PSRAM. Other board revisions need a pin and power review.

[board_pins.h](../main/board_pins.h) is the pin-map source of truth;
[board_i2c.h](../main/board_i2c.h) defines 7-bit I2C addresses.

## Connections

### Buttons, power, and battery

| Function | GPIO | Notes |
| --- | --- | --- |
| PWR button | 18 | Wake and application control |
| BOOT button | 0 | Settings navigation |
| Battery power latch | 17 | Active high |
| Awake LED | 3 | Active low |
| Battery voltage | 4 | ADC1_CH3; fixed ×2 divider |
| Audio rail power | 42 | Active low |
| Speaker amplifier control | 46 | Playback amplifier enable |
| Display power | 6 | Active low |

The external light sensor's pins are listed in [Added light sensor](#added-light-sensor).

### I2C0 — shared control bus

| Signal | GPIO | Role |
| --- | --- | --- |
| SDA | 47 | Bidirectional data |
| SCL | 48 | Clock from ESP32-S3 |

| Device | 7-bit address |
| --- | --- |
| ES8311 audio codec | `0x18` |
| PCF85063 RTC | `0x51` |
| SHTC3 temperature/humidity sensor | `0x70` |

The ES8311 uses I2C for control and I2S for audio samples. Its codec-library
adapter takes the shifted 8-bit address; the shared bus uses 7-bit addresses.

### I2S0 — audio

| Signal | GPIO | Role |
| --- | --- | --- |
| MCLK | 14 | Master clock from ESP32-S3 to ES8311 |
| BCLK | 15 | Bit clock from ESP32-S3 to ES8311 |
| WS | 38 | Word-select clock from ESP32-S3 to ES8311 |
| DIN | 16 | Microphone audio from ES8311 ADC to ESP32-S3 |
| DOUT | 45 | Playback audio from ESP32-S3 to ES8311 DAC |

DIN and DOUT are named from the ESP32-S3's perspective.

### SPI2 — e-paper display

| Signal | GPIO | Role |
| --- | --- | --- |
| SCLK | 12 | SPI clock from ESP32-S3 to display |
| MOSI | 13 | Data from ESP32-S3 to display |
| CS | 11 | Active-low chip select |
| DC | 10 | Data/command selection |
| RESET | 9 | Display reset |
| BUSY | 8 | Refresh status from display to ESP32-S3 |

## Added light sensor

Module: **TEMT6000 ambient light sensor**, sourced from
[Amazon UK](https://www.amazon.co.uk/dp/B08SM32DJL).

| TEMT6000 pin | Board connection |
| --- | --- |
| OUT | GPIO1 (ADC1_CH0), analog input |
| GND | Board ground |
| VCC | GPIO2, switched 3.3 V supply |

Calibrate the sensor with the room light on and off at the installed position.
The firmware uses these readings to set light-on and light-off thresholds,
whether the sensor reading increases or decreases when the light is switched on.

The sensor is powered only while sampling. Both the main CPU and ULP allow it
to settle and average the readings.
ADC1 is shared with battery sensing. The ULP takes over ADC1 during standby.

## Power and bus constraints

- Hold the GPIO17 battery latch high through standby and wake. Only
  **Settings → Power → Shutdown** releases it. USB can still power the board.
- GPIO42 controls the audio rail. Serialize audio and shared I2C work through
  their owning services; honor rail settling and shutdown.
- The onboard microphone reaches the CPU through ES8311/I2S. The ULP cannot
  perform those sound checks, which is why light gates main-CPU wakeups.
- PWR is the button wake source in deep sleep; BOOT does not wake the device.
- Wait for display BUSY completion before sleeping or cutting panel power.
  The e-paper retains its image without power.

## Hardware updates

These optional modifications reduce standby consumption or increase battery
capacity. The project also works with the original board and battery.

### Optional switched I2C pull-ups

Approximate deep-sleep current measured on the project hardware:

| Configuration | Current |
| --- | --- |
| Original board, before firmware audio pin adjustments | 900 µA |
| Original board with firmware audio pin adjustments | 600 µA |
| Firmware adjustments and switched I2C pull-ups | 300–330 µA |

These are standby measurements; wakeups and active operation add to average
consumption. The modified board measured about 330 µA at a 3.32 V battery input,
with codec PVDD at 0 V.

The stock R20/R70 pull-ups connect SDA/SCL to permanent 3.3 V and can supply
the ES8311 through its signal pins while the audio rail is off. Replacing them
with GPIO-powered pull-ups removes this supply path during standby.

> [!IMPORTANT]
> This modification requires soldering skills and work on tiny 0402 components.
> Attempt it only if you are comfortable with that work. Disconnect USB and the
> battery before soldering.

Remove the two original pull-up resistors marked below. A soldering iron with
a tip wide enough to heat both ends together is usually the easiest way to
remove these 0402 parts; lift each resistor only after the solder has melted.

<img src="assets/dark-theme-i2c-hw-original.jpg" alt="Original board with the installed SCL and SDA pull-up resistors marked for removal" width="560">

Fit two external **4.7 kΩ** resistors, sharing GPIO44 as their supply:

| Connection through a 4.7 kΩ resistor | J1 header pins |
| --- | --- |
| GPIO44 → SDA/GPIO47 | 12 → 10 |
| GPIO44 → SCL/GPIO48 | 12 → 8 |

The prototype adapter board below connects the shared resistor supply to **RXD**
(GPIO44), with separate resistor connections to SDA and SCL. The
[manufactured adapter](#manufactured-adapter-board) combines these pull-ups with
the light-sensor connection on one PCB.

<img src="assets/i2c-hw-mod-pcb.jpg" alt="Switchable pull-up adapter board with two 4.7 kΩ resistors and RXD, SDA, and SCL connections annotated" width="480">

Installed prototype adapter and original pull-up resistor positions after removal:

<img src="assets/light-theme-i2c-hw-mod.jpg" alt="Modified board with the switchable pull-up adapter installed and original SDA and SCL pull-up resistors removed" width="480">

Use `firmware-initial-switched-i2c.bin` for initial USB installation or
`firmware-switched-i2c.bin` for portal updates; see the [flashing guide](flashing.md).
These release images enable the GPIO44 pull-up supply. Stock images leave it disabled.

For source builds, enable `CONFIG_SHOWER_MONITOR_SWITCHED_I2C_PULLUPS` under
**Shower Monitor hardware** in `idf.py menuconfig`, or use the
`sdkconfig.defaults.switched-i2c` overlay with the shared defaults. It defaults
off for unmodified boards. GPIO44 is marked RXD on the header; this modification
repurposes UART0 RX. Native USB logging and flashing remain available through
GPIO19/20.

The firmware holds GPIO44 high while awake and low in deep sleep, disables
internal I2C pull-ups, and holds the audio output signals low while audio is off.
The external resistors therefore pull SDA/SCL low during standby without
drawing current from 3.3 V. PWR and ULP light wakeups operate normally.

### Manufactured adapter board

A manufactured PCB combines the light-sensor connection and optional switched
I2C pull-ups on one adapter, replacing the two prototyping boards shown in the
[assembly examples](#assembly-examples).

To order a manufactured board, use the
[Shower Monitor adapter board project on PCBWay](https://www.pcbway.com/project/shareproject/Shower_Monitor_adapter_board_97e638f7.html).

The photos show the unpopulated PCB from both sides and an assembled example
with header pins and two **4.7 kΩ** pull-up resistors fitted at **R1/R2**.
The light-sensor connections are labelled **GND**, **VCC**, and **OUT**; follow
the [light-sensor wiring](#added-light-sensor) above. Select any photo for a larger view.

| PCB top and bottom | Assembled adapter |
| --- | --- |
| [<img src="assets/adapter-board-clean-top-bottom.jpg" alt="Manufactured adapter PCB top and bottom, showing R1/R2 footprints and labelled connections" width="320">](assets/adapter-board-clean-top-bottom.jpg) | [<img src="assets/adapter-board-assembled.jpg" alt="Adapter board assembled with header pins and two 4.7 kΩ I2C pull-up resistors" width="320">](assets/adapter-board-assembled.jpg) |

For the switched pull-ups, complete the [GPIO44 modification](#optional-switched-i2c-pull-ups),
including removing the original **R20/R70** resistors and installing the
`switched-i2c` firmware variant.

### Larger battery

The supplied battery is a **502535, 400 mAh** cell. A **702535, 700 mAh** cell
has been tested and fits the project enclosure. Use a compatible single-cell
Li-ion/LiPo battery rated for 4.2 V charging, and check connector polarity and
enclosure clearance before fitting it.

The board sets charging current to **200 mA** through R35 (820 kΩ), as shown in
the [board schematic](https://github.com/waveshareteam/ESP32-S3-ePaper-1.54/blob/main/04_Hardware/Schematics/ESP32-S3-Touch-ePaper-1.54-Schematic.pdf).
The [ETA6098 datasheet](https://www.eta-semi.com/wp-content/uploads/2022/03/ETA6098_V1.1.pdf#page=2)
specifies a typical **130 mA charge termination current**. This relatively high
cutoff for the small stock battery can leave it slightly undercharged. A larger
cell is expected to reduce that effect and extend battery life; the charger's
termination threshold remains unchanged.

Thicker batteries with higher capacities are planned for testing to improve
the final charge level and time between charges. Only the 702535 replacement
has been confirmed to fit so far.

## Assembly examples

These assemblies show the electronics with the rear cover placed alongside
both enclosure colours. Each example includes the manufactured adapter with
switched I2C pull-ups, followed by an earlier prototype with component
annotations. Select any photo for a larger view.

### Light enclosure

This build uses the [higher-capacity 702535 battery](#larger-battery), mounted
on the rear cover.

[<img src="assets/light-theme-adapter-board-installed.jpg" alt="Manufactured adapter with I2C pull-up resistors installed in the white enclosure" width="640">](assets/light-theme-adapter-board-installed.jpg)

Earlier prototype with separate adapter boards and component annotations:

[<img src="assets/light-theme-assembly-view.jpg" alt="Open white enclosure with annotated electronics and the higher-capacity 702535 battery installed on the rear cover beside it" width="640">](assets/light-theme-assembly-view.jpg)

### Dark enclosure

This build retains the original **502535, 400 mAh** battery on the rear cover.

[<img src="assets/dark-theme-adapter-board-installed.jpg" alt="Manufactured adapter with I2C pull-up resistors installed in the black enclosure" width="640">](assets/dark-theme-adapter-board-installed.jpg)

Earlier prototype with separate adapter boards and component annotations:

[<img src="assets/dark-theme-assembly-view.jpg" alt="Open black enclosure with annotated electronics and the original 502535 battery installed on the rear cover beside it" width="640">](assets/dark-theme-assembly-view.jpg)

See [Enclosure and assembly](../README.md#enclosure-and-assembly) for the
Printables link to printable parts and assembly instructions.

## References

- [Waveshare board documentation](https://docs.waveshare.com/ESP32-S3-ePaper-1.54)
- [Waveshare V2 example sources](https://github.com/waveshareteam/ESP32-S3-ePaper-1.54/tree/main/02_Example/ESP-IDF/V2)
- [SSD1681 datasheet](https://cdn-learn.adafruit.com/assets/assets/000/099/573/original/SSD1681.pdf)
- [TEMT6000 sensor datasheet](https://www.vishay.com/docs/81579/temt6000.pdf)
