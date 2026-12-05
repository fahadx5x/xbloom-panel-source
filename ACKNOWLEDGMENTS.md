# Acknowledgments

xBloom Smart Panel is an independent firmware, written for this panel with ESP-IDF and LVGL. What it knows about the
xBloom Studio machine comes from community work that other people published openly. This file lists only the
references the project actually used, and says what each one gave.

- **Code versus facts:** "Code" means program text that was adapted into this repository. "Facts" means protocol
  values and behaviour that were read and then measured on a real machine, with no program text taken. Only one
  function is adapted code; its licence notice is in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
- **Not contributors:** none of the people below committed to this repository. They are thanked for their published
  work, not listed as authors of this firmware.

## The xBloom protocol

### Mansour Alshekhi: xbloom-py

<https://github.com/Alshekhi/xbloom-py> (MIT)

- **Thanks:** for his open work on the xBloom Studio protocol, and for the rule that keeps pour volumes consistent
  with the recipe.
- **Code (adapted, with notice):**
  - `spread()` in `firmware/components/xbp_machine/src/machine_wire.cpp` re-implements the logic of
    `_gate_consistent_volumes()` (`src/xbloom/ble.py`).
  - It chooses the ratio byte and spreads the water over the pours, so that the machine accepts the recipe.
  - The function carries an attribution comment. The MIT notice and his copyright line are in
    [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
- **Facts:**
  - the BLE frame layout and the recipe encoding;
  - the cup ranges sent in 8104;
  - the grinder's start and stop behaviour;
  - the xBloom account API: fields, endpoints and request encryption.

### Janczykkkko: xbloom-ble

<https://github.com/Janczykkkko/xbloom-ble> (MIT)

- **Thanks:** an important reverse-engineering reference for the xBloom Studio Bluetooth Low Energy protocol, tested
  on machine firmware V12.0D.500.
- **Facts used:**
  - **The no-grind byte:** `NO_GRIND_WIRE = 0xFE`, the grind byte a recipe sends when the grinder is off. It is used in
    `machine_wire.cpp`, and the comment there names it.
  - **The recipe load sequence:** the session start, the dose, the cup range, then the recipe frame. The bytes of this
    project's load test were checked byte for byte against the output of its `build_load_frames`.
  - **The machine's readings:**
    - the weight stream (20501);
    - the 0x1F "armed" activity;
    - the start frame (its 0x42, our 8002);
    - the water reading (40523). Our panel measured it as thousandths of a millilitre.
  - **Its method notes:** `docs/REVERSE-ENGINEERING.md`.
- **No code taken:** xbloom-ble is written in Python, and this firmware is C++. No functions, test files or byte
  strings were copied from it. The expected bytes in our tests were checked against its output. Every frame was then
  measured on a real machine.

### Bruno Azzinnari (brAzzi64): xbloom-ble

<https://github.com/brAzzi64/xbloom-ble> (MIT)

- **Thanks:** for `PROTOCOL.md`, built from captures of the official app.
- **Facts used:**
  - the notification names;
  - the captured brew sequence (8102, 8104, 8004, then 8002 alone);
  - the bypass frame;
  - the grinder report names.
- **No code taken.**

All of these facts were checked on a real machine before the panel used them. See
[docs/BLE_PROTOCOL.md](docs/BLE_PROTOCOL.md).

## Hardware

- **Elecrow:** the documentation and ESP-IDF example for the CrowPanel Advance 4.3"
  (<https://github.com/Elecrow-RD/CrowPanel-Advance-4.3-HMI-ESP32-S3-AI-Powered-IPS-Touch-Screen-800x480>).
  - The project used its pin map, panel timings, and touch and backlight power-up.
  - No code was copied, since the example carries no licence. The facts are in [docs/HARDWARE.md](docs/HARDWARE.md).

## Software and fonts

- [Espressif ESP-IDF](https://github.com/espressif/esp-idf), with NimBLE, Mbed TLS, lwIP and FreeRTOS.
- [LVGL](https://github.com/lvgl/lvgl).
- [esp_littlefs](https://github.com/joltwallet/esp_littlefs) and [littlefs](https://github.com/littlefs-project/littlefs).
- The [Thmanyah](https://thmanyah.com) Arabic typeface, by thmanyah Publishing and Distribution.
- [Inter](https://github.com/rsms/inter) and [Montserrat](https://github.com/JulietaUla/Montserrat).
- Howard Hinnant's public-domain date algorithms.

Licences: [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

## Not used in 1.0

- **Alshekhi/xbloom-studio:** read once for its service names only.
