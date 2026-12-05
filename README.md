# xBloom Smart Panel

**English** · [العربية](README.ar.md)

**Release status: no stable release yet.**
- The first stable release will be **1.0.0**. It has not been released.
- **This source is 1.0.0**: built and checked, not yet signed or published. The code it grew from (1.0.0-rc4-test1)
  has been validated on the panel.
- The last published pre-release is 1.0.0-rc3, in
  [fahadx5x/xbloom-panel-updates](https://github.com/fahadx5x/xbloom-panel-updates/releases).

**Independence:**
- xBloom Smart Panel is an independent project. It is not affiliated with, endorsed by or supported by xBloom or
  Elecrow.
- "xBloom" and "CrowPanel" are trademarks of their owners. They are used here only to name compatible hardware.

## What it is

xBloom Smart Panel is firmware for the **Elecrow CrowPanel Advance 4.3"** touch screen (ESP32-S3). It turns the screen
into a dedicated wall or counter panel for the **xBloom Studio** coffee machine.

- **Your recipe library** is stored on the panel.
- **Brews start over Bluetooth Low Energy.**
- **Brews can be scheduled** locally.
- **Arabic and English** are both fully supported.

It is a new codebase, written from scratch with ESP-IDF and LVGL. It is not a fork of another panel project.

## How it works

- **Recipes:** the panel keeps its recipes, favourites, schedules and settings in its own flash memory. The writes
  survive a power cut.
- **Starting a brew:** the panel connects to the one machine paired in Settings. It loads the recipe, sends the start
  command once, then follows the machine's reports and shows the result.
- **The connection:** the panel connects only for a task and releases the link when the task ends. The machine accepts
  one Bluetooth connection at a time, so the phone app can connect whenever the panel is not using the machine.
- **Wi-Fi:** used for the clock (NTP), the optional xBloom account, and software updates. Brewing from the library and
  the manual pages works over Bluetooth alone.

## Requirements

| Part | Supported |
|---|---|
| Panel | Elecrow CrowPanel Advance 4.3" HMI, board V1.1, V1.2 or V1.3 (one panel tested). See the panel table below |
| Module | ESP32-S3-WROOM-1-N16R8: 16 MB flash, 8 MB octal PSRAM |
| Screen and touch | 800 × 480 RGB IPS panel, GT911 capacitive touch |
| Machine | xBloom Studio, over Bluetooth Low Energy |
| Network | 2.4 GHz Wi-Fi |

Pin map, timings and memory map: [docs/HARDWARE.md](docs/HARDWARE.md).

**Which panels:**

| Panel | Status |
|---|---|
| CrowPanel Advance 4.3" (800 × 480, ESP32-S3-WROOM-1-N16R8), board V1.1, V1.2 or V1.3 | **Tested** on one panel: the only hardware this firmware has been tested on. Its backlight is driven by the STC8H1K28 helper chip, which Elecrow documents from V1.1 on; V1.2 and V1.3 changed only a button, so the three cannot be told apart in software |
| CrowPanel Advance 4.3", board V1.0 | **Not supported:** a different backlight circuit |
| Other CrowPanel Advance sizes (5", 7") and other ESP32-S3 RGB panels | **Not tested and not supported.** They have different pins, timings, touch controllers or resolutions, and must not be flashed with this image |

## Features (this source, 1.0.0)

- **Recipe library:**
  - Create and edit recipes on the panel; the editor checks every value.
  - Mark favourites, which also appear on the home screen.
  - Search with an Arabic and English keyboard.
  - Browse Created, Shared and Favourites.
- **xBloom account (optional):** sign in and sync recipes with your own xBloom account.
- **Brewing:**
  - Start a saved recipe. Water-only recipes (no coffee, no grinding) can be created and saved, but starting them
    stays locked until that path is verified on the machine. Hot water can be poured from the manual Brewer page.
  - Each step is shown live, and every brew ends with a clear result: done, stopped, refused or unknown.
  - The start command goes to the machine once and is never re-sent.
- **Manual pages:**
  - Scale: live weight, tare and timer.
  - Grinder: size and speed.
  - Brewer: volume, temperature and pattern.
- **Bluetooth on demand:**
  - The radio starts only for a task and stops after it, so memory stays free for the screen.
  - It also leaves the machine free for the phone app.
- **Local schedules:**
  - A schedule runs once or daily, set by the start time or by the time the coffee should be ready.
  - Before it can run, you confirm that the machine is prepared (water, coffee, filter and cup).
  - If the recipe changes, the schedule waits until you confirm again.
  - Automatic start is off by default and has to be switched on.
- **Restart safety:** a brew that may have started is never repeated after a power cut or a restart.
- **Screen saver and sleep hours:** a digital clock, a clock with the day, a clock with hands, or the screen off.
- **Settings:** Wi-Fi, clock and time zone, machine pairing, language, screen saver and software update.
- **Signed updates over Wi-Fi:**
  - The panel checks this project's GitHub Releases, and you install an update yourself from the update page. Nothing
    installs on its own.
  - Each image is signed and checked before the panel switches to it.
  - If the new version does not confirm itself, the panel goes back to the previous one.
  - Tested on the panel: an update from GitHub, the refusal of an unsigned image, an image signed with another key and a
    wrong checksum, a download cut halfway, and the automatic return to the previous version.
- **Arabic and English:** full right-to-left layout, Arabic letter shaping, and the Thmanyah Sans typeface.


## Known issues

- **Lines on the display after some hours (KI-002):** after a few hours of running, fixed lines can appear on the left
  of the screen, then go away on their own. The cause is still being investigated. A fix is planned for a later
  software update.
- **A rare restart:**
  - A single restart has been seen after Bluetooth stops (KI-001). It is under watch.
  - A single restart has been seen from outside the firmware, during the first minute after an update (KI-003). It is
    under watch.
  - In both cases no brew is repeated, and an update that has not confirmed itself returns to the previous version.

## Acknowledgments

This panel could talk to the xBloom Studio thanks to people who published their protocol work openly:

- **Mansour Alshekhi, [xbloom-py](https://github.com/Alshekhi/xbloom-py)** (MIT).
  - Thanks for his work on the machine's protocol and on the rule that keeps pour volumes consistent.
  - `spread()` in `machine_wire.cpp` re-implements his `_gate_consistent_volumes()`, with his MIT notice kept.
- **Janczykkkko, [xbloom-ble](https://github.com/Janczykkkko/xbloom-ble)** (MIT).
  - An important reverse-engineering reference for the machine's Bluetooth protocol.
  - We used its protocol facts, including the no-grind byte `NO_GRIND_WIRE = 0xFE` and the recipe load sequence.
    No code was copied.
- **Bruno Azzinnari, [brAzzi64/xbloom-ble](https://github.com/brAzzi64/xbloom-ble)** (MIT).
  - Its `PROTOCOL.md`, from captures of the official app, gave the notification names and the captured brew sequence.
    No code was copied.

Every protocol fact was measured on a real machine before use. Hardware facts come from Elecrow's CrowPanel
documentation, and the firmware is built on ESP-IDF, LVGL and littlefs. The full list, and what each reference gave,
is in [ACKNOWLEDGMENTS.md](ACKNOWLEDGMENTS.md).

## Building (developers)

Requirements: ESP-IDF v5.5.6; for the Arabic interface also Python 3 and the font files (below).

1. **Fonts (Arabic and English):**
   - Generate the bitmap fonts from your own copies of Thmanyah Sans and Inter:
     `python -I tools/fonts/gen_fonts.py --thmanyah <folder> --inter <folder>`.
   - The step by step guide is [tools/fonts/README.md](tools/fonts/README.md).
   - This repository contains no font files and no generated glyphs.
   - Without this step the build still works, but the interface falls back to Montserrat, which has no Arabic glyphs.
2. **Firmware:**

   ```sh
   cd firmware
   idf.py -B build-prod -D SDKCONFIG=build-prod/sdkconfig -D SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.production" build
   ```

   With the fonts in place, the log shows `xbp_ui: private fonts found`.
3. **Signing:** a self-built image is unsigned.
   - Flash it over USB to app0 (0x10000) only, with no erase, so the recipes and settings stay.
   - It cannot install the official over-the-air updates: those are signed with a key that is never published.

## Official firmware or your own build

| | Official firmware | Built from this repository |
|---|---|---|
| Where | Signed images in [xbloom-panel-updates](https://github.com/fahadx5x/xbloom-panel-updates/releases) | You build it with ESP-IDF |
| Signature | Signed with the project's release key | Unsigned |
| Updates over Wi-Fi | Installs the next official signed versions | Cannot install the official updates. Each new version is flashed over USB |
| Arabic font | Thmanyah Sans, embedded under its licence | Only if you have your own licensed copy. Otherwise the interface has no Arabic glyphs |
| Tested | Every release is tested on the panel | Your own changes are your responsibility |

To go back to the official firmware, flash an official signed image over USB to app0. The recipes and settings stay.

## Documentation

- [Architecture](docs/ARCHITECTURE.md)
- [Hardware](docs/HARDWARE.md)
- [BLE protocol](docs/BLE_PROTOCOL.md)
- [Third-party notices](THIRD_PARTY_NOTICES.md)
- [Acknowledgments](ACKNOWLEDGMENTS.md)

## Licence

- **This project's code:** the [MIT License](LICENSE), Copyright (c) 2026 fahadx5x.
  - It covers this project's own source code only.
  - It grants no right to the names "xBloom" or "CrowPanel".
  - Official updates are signed with a private key that is never published, so a modified build is never installed
    over the air on a panel that runs the official firmware.
- **Third-party components:**
  - They keep their own licences: [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) and [licenses/](licenses/).
  - The Thmanyah font is licensed separately by thmanyah Publishing and Distribution, and it is not included in this
    repository. Its glyphs in the official firmware images stay under that licence, not MIT.
