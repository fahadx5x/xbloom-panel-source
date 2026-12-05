# Architecture

## 1. Goals, in order

1. The screen is smooth and responsive. No UI blocking over 150 ms. No lines, tearing or corruption. No false taps.
2. Bounded memory: every buffer and object has an owner and a lifetime. A failed allocation degrades one feature and
   never reboots the panel.
3. Works fully offline (CORE). The network and the xBloom account are additions.
4. Every component can be tested without the screen.

## 2. Components

| Component | Gate | Owns | Runs on |
|---|---|---|---|
| `xbp_core` | N1 | Event queues, service lifecycle, histograms, scroll guard, memory floors. Portable C++ | All tasks, host |
| `xbp_board` (HAL) | N1 | I2C bus, helper MCU (backlight, touch wake), board identity | Callers' tasks |
| `xbp_display` (RGB driver) | N1 | RGB panel, frame buffers, bounce buffers, LVGL display, LVGL task, frame statistics | `lvgl` task, core 1; RGB ISR on the profile's core |
| `xbp_touch` | N1 | GT911 controller, LVGL input device | `touch` task, core 0 |
| `xbp_diag` (diagnostics and logging) | N1 | Patterns, console, measurements, task and heap reports | `diag` task, core 0 |
| `xbp_ui` (UI engine) | N2 | Screens, reusable components, navigation, theme tokens. The only LVGL user besides diag | `lvgl` task |
| `xbp_text` (Arabic text and fonts) | N2 | Thmanyah faces, shaping and BiDi through LVGL, emoji clusters, search keys | `lvgl` task (rendering), any (keys) |
| `xbp_store` (storage and integrity) | N3 | LittleFS mount (never format on failure), atomic files, CRC, recovery journal | `store` task, core 0 |
| `xbp_library` (recipe library, search) | N3 | Recipe model, index, bounded page cache, search | `store` task; the UI reads pages |
| `xbp_machine` (BLE controller + command arbiter) | N4 | NimBLE sessions on demand, single arbiter, command ledger, machine state | `ble` task, core 0 |
| `xbp_brew` (brew workflow) | N4/N6 | Brew page model: armed, brewing, stopped, completed, unknown | Arbiter events |
| `xbp_net` (Wi-Fi and time) | N5 | Wi-Fi, NTP, Asia/Riyadh time zone, trusted-clock state | `net` task, core 0 |
| `xbp_cloud` (account and sync) | N5 | xBloom client, session, incremental sync, conflict policy | `net` task |
| `xbp_sched` (local scheduler) | N6 | Schedules, occurrences, dedup, clock gate; automatic thermal start disabled by default | `sched` timer |
| `xbp_power` (screensaver) | N6 | Idle timers, clock faces, screen off, wake on touch | `lvgl` task |
| `xbp_ota` (OTA manager) | N8 | Manifest, signature, app1 write, health confirmation, rollback | `net` task |

## 3. Service lifecycle

```
Created --init--> Initialized --start--> Running <--suspend/resume--> Suspended
Running/Suspended --stop--> Stopped --start--> Running
a hook fails --> Failed (isolated if the service is not essential)
```

Only `display` and `board` are essential. A failing touch controller, network, account, HA or OTA leaves the screen
running and shows the reason. A service starts when it is needed, not at boot: N1 starts board, display, touch and
diag only.

## 4. Data flow and threading

- **One LVGL thread.** Only the `lvgl` task touches LVGL. Other tasks take `display::lock()` for short, bounded
  updates. From N2 they post events, and the UI applies them on its own task.
- **No blocking work on the UI task.** File I/O runs on `store`, network on `net`, BLE on `ble`. The UI sends a
  request event and receives a result event.
- **Events are values** (`xbp::Event`, 12 bytes): type, source, two words. Payloads stay with their owner (a recipe
  page in the library cache, a frame in the BLE ledger). The event carries an id or revision, and the receiver reads
  through the owner's API.
- **Backpressure.** Queues are fixed-size. A full queue refuses, and the sender coalesces (`post_latest`), retries
  later or drops with a counter. Nothing grows without bound.

## 5. Display pipeline (N1)

```
LVGL task (core 1)          RGB peripheral + ISR (profile core)       Panel
render dirty areas  ──►  frame buffer(s) in PSRAM  ──bounce (internal RAM, 2×N lines)──►  800×480 @ ~36.6 Hz
        ▲                                   vsync ISR ──► semaphore ──► flush returns
        └── touch point (copied, 10 ms) ◄── touch task (core 0) ◄── GT911 over I2C
```

- Timings: 800+4+8+8 by 480+4+8+8 pixels. At 15 MHz that is 27.33 ms per refresh (36.6 Hz); at 16 MHz 25.6 ms (39 Hz).
- Profiles A0 to A5 are compared on the panel. The default is chosen from the measurements (A5 since N3).
- Backlight stays off until the first frame is on the panel.

## 6. Input policy

- Touch is polled at 10 ms by its own task.
- Taps go through `ScrollGuard`.
- Touch areas are at least 48×48 px.

## 7. Memory policy

- **PSRAM:** frame buffers (2×750 KB), the recipe page cache, network buffers, decoded images. Always explicit
  `heap_caps_malloc(MALLOC_CAP_SPIRAM)`.
- **Internal RAM:** bounce buffers, task stacks, the LVGL pool (until measured otherwise), BLE/Wi-Fi driver memory,
  DMA buffers.
- `malloc` keeps ESP-IDF's default (small blocks internal, at least 16 KB to PSRAM). Code that cares asks for a
  capability explicitly.
- Floors (PERFORMANCE_BUDGET.md) are checked before any large allocation (`xbp::psram_room`). Below a floor the
  feature refuses with a reason.
- Every allocation failure is logged with its size and capability.

## 8. Failure handling

| Failure | Behaviour |
|---|---|
| Allocation refused | The feature degrades (no preview, page not loaded, sync postponed); logged; never a reboot |
| Non-essential service fails | Marked Failed, its UI shows the reason, the rest runs |
| Storage file damaged | Use the last good copy with a notice; never repair silently, never format (STORAGE_FORMAT.md) |
| BLE drops during a brew | Machine state Unknown; no command is repeated automatically (BLE_PROTOCOL.md) |
| Clock untrusted | Schedules wait; past occurrences are skipped, never run late by surprise |
| Watchdog | Task WDT on both idle tasks (5 s); a reset reason other than power-on or software is reported at the next start |

## 9. Build variants

| Variant | Contains | Kconfig |
|---|---|---|
| CORE | Display, touch, UI, local library, local scheduler, settings, storage, BLE machine control | `XBP_VARIANT_CORE` |
| CONNECTED | CORE + Wi-Fi, time, xBloom account, cloud sync, OTA | `XBP_VARIANT_CONNECTED` |

`set(COMPONENTS main)` and per-variant `REQUIRES` make the link step itself enforce the variant.
