# Hardware

Elecrow CrowPanel Advance 4.3" HMI. **Tested:** one panel, board V1.1, V1.2 or V1.3. Its backlight answers the
STC8H1K28 helper at 0x30, which Elecrow's wiki documents from V1.1 on (V1.0 drives the backlight through the PCA9557);
V1.2/1.3 changed only a button, with the same hardware and pins, so the three cannot be told apart in software. V1.0
has a different backlight and is not supported. Sources: Elecrow's repository `CrowPanel-Advance-4.3-HMI-ESP32-S3-AI-Powered-IPS-Touch-Screen-800x480`
(commit 6c8611e, read only; it has no licence, so nothing
is copied from it), its ESP-IDF example `IDF_Code/Lesson03-LVGL_Control_LED`, and the Rev 3 hardware log.

| Item | Value | Source / verified |
|---|---|---|
| Module | ESP32-S3-WROOM-1-N16R8 | esptool on the panel (Rev 3 bring-up) |
| Flash / PSRAM | 16 MB QIO / 8 MB octal PSRAM at 80 MHz | Elecrow example; Rev 3 boot log |
| Panel | 800×480 RGB565, 16 data lines | Elecrow |
| RGB pins | B0-B4 21, 47, 48, 45, 38 · G0-G5 9, 10, 11, 12, 13, 14 · R0-R4 7, 17, 18, 3, 46 | Elecrow example (matches Rev 3) |
| Sync pins | HSYNC 40, VSYNC 41, DE 42, PCLK 39, no DISP pin | Elecrow |
| Timing | HSYNC/VSYNC pulse 4, back porch 8, front porch 8; PCLK active on the falling edge | Elecrow |
| Pixel clock | Elecrow 16 MHz, clock idle low · Rev 3 15 MHz, clock idle high | Compared in profile A4 |
| Refresh | 820 × 500 clocks per frame: 27.33 ms at 15 MHz (36.6 Hz), 25.6 ms at 16 MHz (39 Hz) | Computed |
| Touch | GT911 at 0x5D, I2C SDA 15 / SCL 16, 400 kHz, no INT and no RST lines; raw coordinates map 1:1 | Elecrow; Rev 3 |
| Helper MCU | STC8H1K28 at 0x30: backlight 0 = brightest … 245 = off; 250 = wake touch | Elecrow; Rev 3 |
| Touch power-up | Write 250 to 0x30 and pulse GPIO 1 low for 120 ms until 0x30 and 0x5D answer | Elecrow; Rev 3 (bounded to 40 tries) |
| USB | One USB-C through a USB-UART bridge (COM7 here); BOOT + RESET for ROM download mode | Rev 3 |
| RTC chip | Not confirmed (PCA9557 listed, no RTC datasheet). Native uses no hardware RTC: time comes from NTP | Rev 3 log |

## Memory map in use

| Region | Size | Use in Native N1 |
|---|---|---|
| Internal RAM (DIRAM) | 341,760 B | 164,303 B static at link time (LVGL pool 64 KB, IRAM code 70 KB, data 14 KB); the rest is heap |
| PSRAM | 8 MB | Code and read-only data (XIP), 1 or 2 frame buffers of 768,000 B |
| Bounce buffers | 2 × 800 × lines × 2 B | 2 × 16,000 B at 10 lines (internal, DMA-capable) |
| Partitions | see STORAGE_FORMAT.md | Unchanged from the panel |
