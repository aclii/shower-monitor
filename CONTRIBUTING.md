# Contributing

## Build

Use ESP-IDF v6.1 with ESP32-S3 support, CMake 3.22 or newer, and Node.js 24 LTS.
Build and flash instructions are in the
[README](README.md); hardware assignments are in the
[hardware reference](docs/hardware.md).

Dependencies are declared in `main/idf_component.yml` and resolved by ESP-IDF
using `dependencies.lock`. Keep that lockfile with dependency updates.
`sdkconfig.defaults` and `partitions.csv` define the shared build configuration;
local `sdkconfig`, build output, and `managed_components/` are ignored.
The shared CPU default is 160 MHz; existing local settings take precedence.

Run `npm ci --prefix web` before building firmware. CMake builds and compresses
the Svelte portal when its sources change; all assets are embedded in the image
and included in OTA updates. No internet connection is needed to use the portal.

Application services and the ULP program live in `main/`, the Svelte frontend
in `web/`, the captive DNS component in `components/`, and host tests with
hardware stubs in `tests/host/`.
Developer scripts live in `tools/`; design and user documentation live in `docs/`.

The release version is the root `project(firmware VERSION ...)` value.
The CMake target produces `build/firmware.bin` and `build/firmware.elf`;
`main/project_include.cmake` sets the image application identifier to
`shower_monitor`. The portal, Device info, and MQTT discovery read the running
image's version. Portal updates must match its application identifier.

After building, prepare the initial installation image with:

```sh
idf.py merge-bin -o firmware-initial.bin
```

This reads the generated flash arguments and combines the bootloader, partition
table, OTA metadata, and application at their build-defined offsets. The output
is `build/firmware-initial.bin`, flashed at `0x0`; see the
[browser installation guide](docs/flashing.md).
Flashing this image erases all previously stored settings and calibrations.

## Releases

Every release includes both hardware variants:

| Hardware | Portal update | Initial USB installation |
| --- | --- | --- |
| Stock board | `firmware.bin` | `firmware-initial.bin` |
| GPIO44 switched I2C pull-ups | `firmware-switched-i2c.bin` | `firmware-initial-switched-i2c.bin` |

CI builds each variant with an isolated `build/sdkconfig`, using
`sdkconfig.defaults` for stock boards and additionally
`sdkconfig.defaults.switched-i2c` for modified boards. It verifies the generated
GPIO44 setting before uploading uniquely named binaries and debug symbols.
Local ignored settings do not select the CI hardware variant.

To build the same configurations locally without changing your normal `sdkconfig`:

```sh
idf.py -B build/stock -DSDKCONFIG="$PWD/build/stock/sdkconfig" \
  -DSDKCONFIG_DEFAULTS=sdkconfig.defaults build
idf.py -B build/switched-i2c -DSDKCONFIG="$PWD/build/switched-i2c/sdkconfig" \
  -DSDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.defaults.switched-i2c" build
```

Set the version in `CMakeLists.txt`, commit the changes, and publish a GitHub
release with the matching tag, such as `v1.0.0`. CI builds the tagged commit,
checks that the tag matches the firmware version, and attaches all four binaries
after source checks and the build succeed. This also applies to GitHub pre-releases.
Wait for CI to finish before sharing the release download links. If a job fails,
check its log before retrying or preparing a corrected release.
Recreated releases still build the commit referenced by their tag; update the
tag if the workflow or source has changed.

## Checks

Install ClangFormat 14, Cppcheck, ShellCheck, actionlint 1.7.12, Python 3,
ripgrep, Bash, and a host C compiler with
AddressSanitizer and UndefinedBehaviorSanitizer support. Run from the project root:

```sh
npm ci --prefix web
npm --prefix web run format:check
npm --prefix web run check
npm --prefix web test
npm --prefix web run build
cd web
npx playwright install chromium
npm run test:browser
cd ..
actionlint
shellcheck tools/*.sh
bash tools/check-code.sh format-check
bash tools/check-code.sh static
bash tools/test-host.sh
python3 tools/generate_pixel_font.py
git diff --exit-code -- main/fonts
idf.py build
```

Apply formatting with `bash tools/check-code.sh format`. Generated fonts and
managed dependencies are excluded. Regenerate fonts using the
[font guide](main/fonts/README.md).

[GitHub Actions](.github/workflows/ci.yml) runs on pull requests, pushes to
`main`, published releases, and manual requests. The source job uses Ubuntu 22.04
for ClangFormat 14, Cppcheck, ShellCheck, workflow linting, generated-font checks,
and sanitizer host tests. A Node.js 24 job checks the portal's formatting, types,
logic, compressed size, and desktop/mobile behavior in Chromium using simulated
device responses. The firmware matrix embeds that tested asset artifact in the official
`espressif/idf:v6.1` container using only committed defaults and locked
dependencies. It fails if dependency resolution changes `dependencies.lock`.
Each hardware variant's initial image, application image, ELF, and map artifact
is retained for 14 days.

Checkout and artifact actions are pinned to commit hashes; Dependabot checks
for updates weekly.
When changing the SDK or component versions, review the lockfile and verify a
build from a fresh checkout as well as device behavior.

Host tests cover storage and configuration failures, session arithmetic and
scheduling, menu navigation, and sound-controller behavior with hardware/DSP stubs.
They do not validate peripheral timing, rendered output, classifier accuracy,
target stack usage, or sleep current.

## Portal development

Run `SHOWER_DEVICE_URL=http://DEVICE_IP npm --prefix web run dev` to use the
development server with a device on your network. Its `/api` requests are
forwarded to the device; saving a form changes that device's settings.
Browser tests use local simulated responses and never contact hardware.

The Svelte portal provides a summary-only Overview, Connectivity for Wi-Fi,
MQTT and meter details, and Sensors for battery and room-light readings and
calibration. Water session provides timing, periodic checks, and beep settings.
Device provides location, time zone, UI theme, and firmware updates. All controls use
the firmware APIs.

`npm --prefix web run build` writes `web/dist/`, including a manifest of the five
embedded files. Their combined size must stay below 100 KiB. CI passes these
files to CMake with `-DPORTAL_ASSETS_DIR=/absolute/path/to/web/dist`; a normal
developer build generates them in `build/web_portal/`. Node.js is only needed
when generating assets. Keep `web/package-lock.json` with dependency updates.

Use `npm --prefix web run format` for frontend formatting. Pause status polling
when the page is hidden, preserve unsaved edits during polling, and keep all
fonts and assets local to support the setup AP without internet access.
Firmware uploads send the application image as a raw binary body. Keep upload
progress separate from the device's installation acknowledgement, and pause
status polling until installation fails or the portal is reloaded after restart.

## Code conventions

- Keep application policy on the application task and hardware access in its
  owning service. See [Architecture](docs/architecture.md).
- Prefix public functions and types with their module name. Use `static` for
  private functions, `s_` for service-private persistent state, and explicit
  units such as `_ms`, `_seconds`, `_mv`, and `_litres`.
- Define shared GPIOs and ADC channels in `board_pins.h`, I2C addresses in
  `board_i2c.h`, and product identity in `app_identity.h`.
- Public headers describe initialization, task context, blocking behavior,
  buffer ownership, and outputs on failure.
- Return `esp_err_t` for recoverable service failures. Validate before side
  effects, clean up acquired resources, and preserve the first error.
  Reserve `ESP_ERROR_CHECK` for required startup or power-lock invariants.
- Treat NVS encodings as persistent interfaces. Validate records and version
  incompatible layouts. Publish cached settings only after a successful commit.

Add meaningful host coverage for storage, failure handling, and session logic
changes. Changes to audio, display, standby, or wake behavior also need device
checks. Describe the resulting behavior, checks run, and remaining limitations
in the change description. Keep the setup defaults and architecture docs aligned
with the code; use Git history for development chronology.

## License

Project code is distributed under the [MIT license](LICENSE). Dependencies
keep their original licenses; see the license files shipped with ESP-IDF and
the managed components when redistributing firmware.
