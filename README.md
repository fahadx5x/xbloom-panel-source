<p align="center"><picture>
  <source media="(max-width: 600px) and (prefers-color-scheme: dark)" srcset="docs/images/xbp-readme-en-dark-mobile.svg">
  <source media="(max-width: 600px)" srcset="docs/images/xbp-readme-en-light-mobile.svg">
  <source media="(prefers-color-scheme: dark)" srcset="docs/images/xbp-readme-en-dark.svg">
  <img alt="xbp — xBloom Smart Panel: Arabic and English touch panel for the xBloom Studio" src="docs/images/xbp-readme-en-light.svg" width="100%">
</picture></p>

<p align="center"><b>English</b> · <a href="README.ar.md">العربية</a></p>

<sub>Independent project, not affiliated with xBloom or Elecrow. "xBloom" and "CrowPanel" are trademarks of their owners.
The MIT licence covers the source code only; it does not cover the xbp logo, icons or the project's original artwork
(see [docs/images/NOTICE-brand.md](docs/images/NOTICE-brand.md)). Artwork set in IBM Plex Sans Arabic (SIL OFL 1.1).</sub>

[Install or update](#install-or-update) · [Hardware](#hardware) · [Build from source](#build-from-source) · [Known issues](#known-issues)

xBloom Smart Panel is independent ESP-IDF and LVGL firmware for the **Elecrow CrowPanel Advance 4.3″**. It keeps recipes and schedules on the panel, controls the **xBloom Studio** over Bluetooth Low Energy (BLE), and offers an English and right-to-left Arabic interface.

**Stable firmware · [v1.0.0](https://github.com/fahadx5x/xbloom-panel-updates/releases/tag/v1.0.0)**. This repository contains the source. The release page has the project's signed firmware, checksums, and release notes.

**Website and user guide · [xbp.alnassar.live](https://xbp.alnassar.live/en)**. The [guide](https://xbp.alnassar.live/en/docs) covers setup, recipes, brewing, schedules and updates. You can [install 1.0.0 from your browser](https://xbp.alnassar.live/en#install).

## Video

[![xbp: a smart panel for xBloom Studio (video, in Arabic)](https://img.youtube.com/vi/FtwNnNZCs6Y/maxresdefault.jpg)](https://www.youtube.com/watch?v=FtwNnNZCs6Y)

The videos are in Arabic.

- [Browser installation walkthrough](https://www.youtube.com/watch?v=xXcXJOL8EvI)

## Install or update

1. [Check your panel model and board revision](#hardware).
2. If your panel is already running a signed **1.0.0 release candidate**, connect it to Wi-Fi. Tap the machine name in the status bar to open **Settings**, then go to **Software update → Check for update → Install**. The panel verifies the image before switching to it and rolls back if the new firmware fails to confirm startup.
3. Open **Settings → Machine** to select your xBloom Studio, then open **Recipes** to create or choose a recipe.

For a first installation, use the [browser installer](https://xbp.alnassar.live/en#install) with Chrome or Edge on a computer and a USB data cable. It **erases the whole panel**, including anything stored on it. It is for board V1.1–V1.3 only ([check yours](#hardware)). The release page documents the update from a release candidate.

## What the panel does

| Feature | What you can do |
| --- | --- |
| **Recipes** | Create, edit, search, and favorite recipes. Browse Created, Shared, and Favorites. Sign in to your xBloom account for optional two-way sync. |
| **Brewing** | Follow brew stages and the final result on the panel. For water-only recipes, the FreeSolo Brewer requires at least 30 mL per pour. |
| **Manual controls** | View live weight, tare, or use the scale timer. Set grind size and speed. Control water volume, temperature, and pour pattern on the Brewer page. |
| **Schedules** | Set a one-time or daily schedule by start time or ready time. Automatic brewing is off by default. Enable it and confirm the machine is prepared for each occurrence. Recipe changes require a new confirmation. |
| **Display** | Use Arabic or English, choose a clock or screen-off screensaver, and set sleep hours. |

![Connection diagram showing a local recipe library on the panel, Bluetooth to the xBloom Studio, and Wi-Fi for time sync, updates, and optional account sync](docs/images/panel-connections-en.png)

The recipe library and manual controls work over BLE without Wi-Fi. The panel releases the Bluetooth link after each task so the phone app can connect. Scheduled automatic brewing requires a synced clock. The panel sends the brew start once and does not retry a brew that might already have started after a restart.

## Hardware

| Part | Requirement |
| --- | --- |
| **Touch panel** | Elecrow CrowPanel Advance 4.3″ HMI with the STC8H1K28 backlight controller, board V1.1, V1.2, or V1.3 |
| **Module** | ESP32-S3-WROOM-1-N16R8, 16 MB flash, 8 MB octal PSRAM |
| **Display and touch** | 800 × 480 RGB IPS, GT911 capacitive touch |
| **Coffee machine** | xBloom Studio over BLE |
| **Network** | 2.4 GHz Wi-Fi for clock sync, account sync, and updates |

The project tested **one panel** from the V1.1–V1.3 hardware family. Firmware cannot identify the exact revision within that family. **V1.0 uses a different backlight circuit.** Other screen sizes and other ESP32-S3 RGB panels are also outside the supported hardware. See the [hardware notes](docs/HARDWARE.md) for pins and display timings.

## Build from source

Use [ESP-IDF v5.5.6](https://github.com/espressif/esp-idf/releases/tag/v5.5.6) in an ESP-IDF terminal.

1. For Arabic rendering, generate bitmap glyphs from your own licensed Thmanyah Sans files and the specified Inter files. Follow the [font setup guide](tools/fonts/README.md) from the repository root. The repository excludes the font files and generated glyphs. A build without them uses Montserrat and cannot display Arabic text.
2. Build the application from the repository root.

   ```sh
   cd firmware
   idf.py -B build-prod -D SDKCONFIG=build-prod/sdkconfig -D SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.production" build
   ```

   With the private fonts present, CMake prints `xbp_ui: private fonts found` while configuring the build.

| | Project release | Local build |
| --- | --- | --- |
| **Firmware image** | [Signed release image](https://github.com/fahadx5x/xbloom-panel-updates/releases/tag/v1.0.0) | `firmware/build-prod/xbp_native.bin`, unsigned |
| **Updates** | Uses the project's signed Wi-Fi update channel | USB only, with a compatible bootloader. Unsigned: no official over-the-air updates. |
| **Arabic glyphs** | Included under the font's separate licence | Generate locally using the [font setup guide](tools/fonts/README.md). |

For an app-only USB write to a panel already configured with this project's bootloader and partition layout, verify the active boot slot first. `app0` starts at `0x10000`. Writing only that partition without a full-chip erase leaves NVS and the recipe data partition intact. See the [partition table](firmware/partitions.csv).

### Official updates and your own builds

- **Official firmware.** Over-the-air updates come only from the project's signed releases in [xbloom-panel-updates](https://github.com/fahadx5x/xbloom-panel-updates/releases). A panel installs an update only if it carries a valid signature from the same release key as the firmware it is running.
- **Your own build.** An image built from this source is unsigned. It does not receive the project's over-the-air updates, and it cannot install them, because the signed-update check needs signed running firmware and the release key is not public. Write your builds over USB, and return to an official release over USB as well.
- **Settings.** `CONFIG_XBP_OTA_REPO` in [Kconfig](firmware/main/Kconfig.projbuild) only sets which GitHub repository the panel checks; the source default is a placeholder. The [production preset](firmware/sdkconfig.production) sets `CONFIG_XBP_OTA_ALLOW_PRERELEASE=y`; set it to `n` if your build should ignore pre-releases. Neither setting makes a build signed.

## Known issues

| ID | What has been observed |
| --- | --- |
| `KI-002` | Lines can appear on the left of the display after several hours and then clear on their own. The cause is under investigation. |
| `KI-001` | One restart was observed after Bluetooth stopped. |
| `KI-003` | One restart was observed during the first minute after an update. |

When [reporting an issue](https://github.com/fahadx5x/xbloom-panel-source/issues), include the firmware version, board revision if known, and the steps that led to the problem.

## Documentation

[Architecture](docs/ARCHITECTURE.md) · [Hardware](docs/HARDWARE.md) · [BLE protocol](docs/BLE_PROTOCOL.md) · [Partition table](firmware/partitions.csv) · [Font setup](tools/fonts/README.md)

Thanks to Mansour Alshekhi ([xbloom-py](https://github.com/Alshekhi/xbloom-py)), Janczykkkko ([xbloom-ble](https://github.com/Janczykkkko/xbloom-ble)), and Bruno Azzinnari ([xbloom-ble](https://github.com/brAzzi64/xbloom-ble)) for publishing their protocol work. The [acknowledgments](ACKNOWLEDGMENTS.md) detail the references and the adapted pour-volume logic.

## Licence

The project's source code is [MIT-licensed](LICENSE). The MIT licence does not cover the xbp logo, icons or the project's original artwork; see the [brand notice](docs/images/NOTICE-brand.md). Third-party components and the Thmanyah Sans glyphs embedded in the signed firmware retain their own licences. See the [third-party notices](THIRD_PARTY_NOTICES.md) and [licence texts](licenses/).

xBloom Smart Panel is an independent project. xBloom and Elecrow have no affiliation with, endorsement of, or support role in the project. xBloom and CrowPanel are trademarks of their respective owners.
