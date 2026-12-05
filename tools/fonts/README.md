# Fonts: building the Arabic and English interface

The panel draws text from bitmap fonts generated at build time. The official typefaces are **Thmanyah Sans**
(Arabic, the official Arabic typeface of xBloom Smart Panel) and **Inter** (digits and Latin).

**This repository contains no font files and no generated glyphs.** Each builder provides the font files on their
own machine.

`gen_fonts.py` generates these fonts:

| Name | Font | Size |
|---|---|---|
| `th_m20`, `th_m22`, `th_m26` | Thmanyah Sans Medium | 20, 22, 26 px |
| `th_b26`, `th_b32`, `th_b40` | Thmanyah Sans Bold | 26, 32, 40 px |
| `in_r44` | Inter Regular | 44 px |
| `in_m64` | Inter Medium | 64 px |
| `in_b120` | Inter Bold | 120 px, digits only |

Without them the firmware still builds, but it falls back to LVGL's Montserrat, which has no Arabic glyphs.

## Build with Arabic

1. **Get the font files**, and keep them outside the repository.
   - **Thmanyah Sans** `thmanyahsans-Medium.otf` and `thmanyahsans-Bold.otf`, under thmanyah's own licence.
   - **Inter 4.1** `Inter-Regular.ttf`, `Inter-Medium.ttf` and `Inter-Bold.ttf`, from the `extras/ttf` folder of
     `https://github.com/rsms/inter/releases/download/v4.1/Inter-4.1.zip`. The zip's SHA-256 is
     `9883fdd4a49d4fb66bd8177ba6625ef9a64aa45899767dde3d36aa425756b11e`. Inter is under the SIL Open Font License
     1.1 (`licenses/Inter-OFL-1.1.txt`).

   The generator refuses any file whose SHA-256 differs from `inputs.sha256`, so every build draws the same glyphs.

2. **Install the Python tools** (pinned in `requirements.txt`) in a virtual environment of their own:

   ```sh
   python -m venv .fontvenv
   .fontvenv/bin/python -m pip install -r tools/fonts/requirements.txt
   ```

   On Windows, use `.fontvenv\Scripts\python.exe`.

3. **Generate** from the repository root, naming your own folders:

   ```sh
   .fontvenv/bin/python -I tools/fonts/gen_fonts.py --thmanyah <folder with the Thmanyah files> --inter <folder with the Inter files>
   ```

   - Instead of the options, you can set `THMANYAH_DIR` and `INTER_DIR`.
   - The output goes to `firmware/fonts-private/*.c`, which Git ignores. Never commit it: it is derived from the font
     files.
   - Two runs from the same files give byte-identical output.

4. **Build.** The firmware picks the fonts up automatically: the build log shows `xbp_ui: private fonts found`. Use
   the build command in the main README.

## What the generator does

- Every glyph comes from HarfBuzz shaping the letter in a real joining context (next to beh), so the font's own
  contextual forms are used.
- Lam-alef is one composed glyph, and marks are stored centred with no advance.
- An eighth of the line height is added below the baseline, so that a kasra under a deep letter has room.
- Advances are rounded to whole pixels.
- Each result is stored under the presentation-form code point that `xbp::text::shape()` emits. The table of forms
  is `firmware/components/xbp_text/src/arabic_forms.inc`, and the shaper and the generator share it.

## Licences

| Font | Licence | What is distributed |
|---|---|---|
| Thmanyah Sans | thmanyah's licence; the official Arabic typeface of this project | In this repository: nothing. In the official firmware images: generated glyph bitmaps only |
| Inter 4.1 | SIL Open Font License 1.1, `licenses/Inter-OFL-1.1.txt` | In this repository: nothing. In the firmware images: generated bitmaps, with the licence kept |

The project's MIT License does not cover the fonts or their generated glyphs.
