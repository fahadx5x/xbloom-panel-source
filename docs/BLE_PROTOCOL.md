# xBloom Studio BLE protocol: what xBloom Smart Panel implements

This page describes the protocol as this firmware uses it. Each item says where it stands:
- **Verified:** measured on the owner's xBloom Studio from this panel (machine firmware V12.0D.500, read from 40521,
  sessions of 2026-11-22 to 2026-11-26).
- **Reference:** taken from the public references below and implemented, but not yet measured on the machine.
  Anything a reference says that is not implemented is left out.

The code is `firmware/components/xbp_machine` (frames, recipe controller, manual pages) and
`firmware/components/xbp_ble` (the NimBLE link).

## References and credit

- **xbloom-py:** by Mansour Alshekhi, MIT (<https://github.com/Alshekhi/xbloom-py>).
  - It gave the frame layout, codes, recipe encoding and cup ranges.
  - `spread()` in `machine_wire.cpp` adapts its `_gate_consistent_volumes()`. The copyright notice and licence are in
    [THIRD_PARTY_NOTICES.md](../THIRD_PARTY_NOTICES.md).
- **Janczykkkko/xbloom-ble:** MIT (<https://github.com/Janczykkkko/xbloom-ble>). Reverse-engineering notes that gave
  the no-grind byte `NO_GRIND_WIRE = 0xFE`, the recipe load order, and the activity and weight readings. Facts only.
- **brAzzi64/xbloom-ble:** by Bruno Azzinnari, MIT (<https://github.com/brAzzi64/xbloom-ble>). `PROTOCOL.md`, from
  captures of the official app, gave the captured brew sequence and the notification names. Facts only.

## Link

| Item | Value | Status |
|---|---|---|
| Service | `0000e0ff-3c17-d293-8e48-14fe2e4da212` | Verified |
| Characteristics | FFE1 (write) and FFE2 (notify), both must be present | Verified |
| Write type | Write Command (without response) | Verified |
| MTU | The panel asks for 256 before discovery, because replies are longer than 20 bytes | Verified (no reply without it) |
| Links | One central at a time. The phone app holds the link while it is connected, so the panel releases it after each task | Verified |
| Identity | The machine chosen in Settings > Machine, pinned by address and address type, never by name | Panel rule |

## Frame

`58 <dir> 01 <code LE16> <total length LE32> 01 <payload> <CRC-16/KERMIT LE16>`
- `dir` is 01 from panel to machine and 02 from machine to panel.
- The CRC covers every byte before it.
- Frames are 12 to 1024 bytes.

Status: verified. Every frame the panel sent was echoed.

## Codes the panel writes

| Code | Use | Payload | Status |
|---|---|---|---|
| 8100 | Handshake, at the start of every session | u32 [185, 1] | Verified. The machine then wakes: activity 29, then Home (1) or Auto (65). The panel waits for it, 5 s at most. |
| 8003 / 8014 | Scale: enter / quit | none | Verified |
| 8500 | Scale: tare | none | Verified |
| 8006 / 8012 | Grinder screen: enter (also when the size or speed changes) / quit | u32 [size, rpm] | Verified |
| 3500 / 3505 | Grind / stop the grinder | u32 [1000, size, rpm] / none | Verified. The machine ends the grind itself when the dose is used up (40507 or 16). 3505 is the panel's safety stop. |
| 8007 / 8013 | Brewer screen: enter / quit | u32 pattern, f32 temperature × 10 | Verified |
| 4506 | Pour water | f32 flow × 10, f32 volume × 10, f32 temperature × 10, 0, pattern | Verified (30 ml test, then live use) |
| 4507 | Stop the pour | none | Verified |
| 8102 | Recipe: bypass and dose | u32 [0, 0, dose g] | Verified |
| 8104 | Recipe: cup range | f32 max, f32 min: 200 / 80 for xPod, Other and Tea; 110 / 90 for Omni | 200 / 80 verified; 110 / 90 is a reference value |
| 8001 | Recipe with the grinder | blob, below | Verified (the machine showed the recipe, then brewed it) |
| 8004 | Recipe without the grinder | blob with the grind byte 0xFE | Reference (`NO_GRIND_WIRE`); not yet loaded on the machine |
| 8002 | Execute: start the loaded recipe | none | Verified. Written once per brew, after the owner's second tap; never re-sent. |
| 40519 | Stop a running recipe | none | Reference; implemented, not yet used on the machine |
| 8017 | Quit a loaded recipe before it starts | none | Reference; implemented, not yet used on the machine |
| 40518 / 40524 | Pause / resume | none | **Blocked.** The references disagree on its meaning. |

**Manual temperatures:**
- The page's range is 39-96 °C.
- The ends mean room temperature and boiling, and go out as 20 and 98.
- The values between pass through unchanged.

## Recipe blob (8001 / 8004)

`count | per pour: [ml ≤ 127, temperature, pattern, agitation] … [−pause s, 0, rpm (first pour only), flow × 10] |
grind (1-80, or 0xFE without the grinder) | ratio byte`

- **Long pours:** a pour above 127 ml is split into blocks of at most 127 ml.
- **Pattern on the wire:** 0 centred, 1 circular, 2 spiral.
- **The machine's check:** it accepts a recipe only when trunc(ratio byte / 10 × dose) in float32 equals the sum of
  the pour volumes.
  - `spread()` chooses the ratio byte and spreads the integer total over the pours, largest remainder first. The
    algorithm is xbloom-py's.
  - Verified by hand on a loaded 3-pour recipe: trunc(8.0 × 20) = 160 = the sum on the wire.

## What the machine reports

| Code | Meaning | Status |
|---|---|---|
| Echo of each code | The frame was taken. The panel waits 3 s for it before the next frame. | Verified |
| Long reply with refusal bits | Refused: no water, not home, not ready, restore after a power cut, recipe rejected, busy | Reference bits; the refusal path is host-tested |
| 8023 | Activity: 1 Home, 3 Brewer, 4/5 Scale, 29 Starting, 31 Armed, 30 / 34 / 16 / 35 brewing stages, 36 Done, 65 Auto | Verified |
| 40510 | Pour index during a recipe | Verified |
| 40512 / 40513 | Recipe complete / abandoned | 40512 is a reference end; the brew ended with the controller's evidence and then 36 |
| 20501 | Scale weight, f32 grams, about 10 Hz | Verified |
| 40523 | Water poured, f32 thousandths of a ml | Verified (S5: 30000 = 30 ml) |
| 40505, 40526, 40507 | Burr position, grinder state, grinder stopped | Verified (40507 ends a grind) |
| 40521 | Machine information and firmware version | Verified |
| 40522, 40517, 8204, 8203 | Faults: no water, no beans, dose or water error, gear error | Reference |

## Engine rules (this firmware)

- **Sessions:**
  - At rest there is no scan and no link.
  - A session opens only for a task, to the pinned machine, within 15 s.
  - It is released 5 s after a confirmed end.
- **One arbiter** owns every command and its state: idle, armed, brewing, stopped, completed, unknown.
  - A ledger entry is written before a command takes effect.
  - Before a pour, a grind or Execute, a lock is saved on the panel; if it cannot be saved, nothing is sent.
- **Every frame is written once and waits for its echo.** Nothing is ever re-sent. A refused step is never followed
  by the next one.
- **Stop** pre-empts everything. One stop per run on the wire.
- **Unknown:** if the link drops or the result is ambiguous after a start, the state becomes Unknown and nothing more
  is written. An idle report does not prove what ran; only a confirmed stop or the owner's acknowledgement reopens
  Start.
- **No two runs at once.** A new request while one is armed or brewing is refused with a reason. A recipe does not
  load while a manual page holds the machine.
- **Water-only recipes** can be saved, but starting them stays locked until the 8004 path is verified on the machine.
  Hot water can be poured from the manual Brewer page.

## Recipe end evidence (`machine_ctl.cpp`)

| State | Evidence | Next | Why |
|---|---|---|---|
| Starting (8002 echoed) | Started activity (0x22, 0x10, 0x23, 0x3B, and the verified stages) | Brewing | The run is seen |
| Starting | Finished (0x24, 0x41), 40512, Home | Stays Starting (recorded) | No end without a run seen; the 30 s start wait decides |
| Starting / Brewing | 40513 (abandoned) | Stopped | The machine says the run ended |
| Brewing | 0x24, 40512, 0x41 after brewing in the same run | Completed | |
| Brewing | 40511 (end of a pour) | Brewing (deadline renewed) | A pour ended, not the brew |
| Stopping (echo awaited) | 40513 | Stopped | Explicit stop evidence |
| Stopping (stop echoed) | Home, 0x24, 0x41, 40513 | Stopped | The stop was taken and the machine is idle |
| Unknown | Started activity | Brewing | The run is live again |
| Unknown | Home, 0x24, 0x41, 40512, 40513 | Stays Unknown | Only a confirmed stop or the owner's acknowledgement reopens Start |

## Not yet verified on the machine

- The no-grind recipe (8004 with 0xFE), and the Omni cup range 110 / 90.
- Stop (40519) and quit (8017) for a recipe.
- What pause (40518) does. It stays blocked.
