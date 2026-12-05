# Third-party notices

xBloom Smart Panel firmware (1.0.0-rc1 and later) contains the third-party software and fonts below. Each one keeps its own
licence. This project's own code is under the MIT License (`LICENSE`), which does not change any licence below. This file is shipped with every firmware release, and it is the notice that the "binary form" clauses
below require.

Audit: 2026-11-29 (updated 2026-11-30), against the components linked into the Production image (`firmware/build-prod`,
`project_description.json`) and the source tree.

## 1. Code adapted into this project's source

This is the only adapted code in the firmware. Everything else was written for this project.

### xbloom-py, by Mansour Alshekhi (MIT)

- **Code:** `firmware/components/xbp_machine/src/machine_wire.cpp`, the function `spread()` (used by `plan_load()`).
- **Origin:** a C++ re-implementation of the logic of `_gate_consistent_volumes()` in xbloom-py (`src/xbloom/ble.py`,
  commit `b18e909`). The function carries an attribution comment.
- **What it does:** it chooses the recipe ratio byte and spreads the water over the pours, so that the machine's
  float32 consistency check accepts the recipe.
- **Source:** https://github.com/Alshekhi/xbloom-py

The xbloom-py licence, kept as published:

```
MIT License

Copyright (c) 2026 Mansour Alshekhi

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

### Public-domain algorithms

- **Civil date conversion:** `days_from_civil()` and its inverse, in `xbp_sched` and `xbp_ui`. They follow
  Howard Hinnant's published algorithms (*chrono-Compatible Low-Level Date Algorithms*), which he released to the
  public domain.

## 2. Libraries compiled into the firmware

| Component | Version | Licence | Licence text |
|---|---|---|---|
| ESP-IDF (Espressif), including the drivers, `esp_lcd`, `esp_http_client`, `esp-tls`, `app_update`, `nvs_flash`, `esp_wifi`, `esp_phy`, `esp_coex` and the Bluetooth controller libraries | 5.5.6 | Apache-2.0 | [licenses/Apache-2.0.txt](licenses/Apache-2.0.txt) |
| Apache Mynewt NimBLE (Bluetooth host, in ESP-IDF) | ESP-IDF 5.5.6 | Apache-2.0, with a NOTICE (below) | [licenses/Apache-2.0.txt](licenses/Apache-2.0.txt) |
| Mbed TLS (in ESP-IDF) | ESP-IDF 5.5.6 | Apache-2.0 (dual-licensed Apache-2.0 OR GPL-2.0-or-later; used under Apache-2.0) | [licenses/Apache-2.0.txt](licenses/Apache-2.0.txt) |
| FreeRTOS kernel (in ESP-IDF) | ESP-IDF 5.5.6 | MIT | ESP-IDF `components/freertos/FreeRTOS-Kernel/LICENSE.md` |
| lwIP (in ESP-IDF) | ESP-IDF 5.5.6 | BSD-3-Clause, © 2001-2002 Swedish Institute of Computer Science | ESP-IDF `components/lwip/lwip/COPYING` |
| wpa_supplicant (in ESP-IDF) | ESP-IDF 5.5.6 | BSD-3-Clause, © 2002-2022 Jouni Malinen and contributors | ESP-IDF `components/wpa_supplicant/COPYING` |
| http_parser (in ESP-IDF) | ESP-IDF 5.5.6 | MIT, © Joyent, Inc. and other Node contributors; based on NGINX, © Igor Sysoev | ESP-IDF `components/http_parser/LICENSE.txt` |
| newlib C library (in the ESP-IDF toolchain) | ESP-IDF 5.5.6 | BSD-style licences of its authors | ESP-IDF `components/newlib/COPYING.NEWLIB` |
| GCC runtime (libgcc, libstdc++) | ESP-IDF 5.5.6 toolchain | GPL-3.0 with the GCC Runtime Library Exception (allows any licence for the firmware) | gnu.org/licenses/gcc-exception-3.1 |
| espressif/esp_lcd_touch | 1.1.2 | Apache-2.0 | [licenses/Apache-2.0.txt](licenses/Apache-2.0.txt) |
| espressif/esp_lcd_touch_gt911 | 1.1.3 | Apache-2.0 | [licenses/Apache-2.0.txt](licenses/Apache-2.0.txt) |
| LVGL | 9.5.0 | MIT, © 2025 LVGL Kft | below |
| joltwallet/esp_littlefs | 1.23.1 | MIT, © 2020 Brian Pugh | below |
| littlefs (in esp_littlefs) | 1.23.1 | BSD-3-Clause, © 2017 Arm Limited, © 2022 the littlefs authors | below |

**Before a public release:** generate an SBOM for the exact image, with Espressif's `esp-idf-sbom` and the `sbom.yml`
files in ESP-IDF. Check it against this table.

### NimBLE NOTICE

```
Apache Mynewt NimBLE
Copyright 2015-2022 The Apache Software Foundation
Modifications Copyright 2017-2022 Espressif Systems (Shanghai) CO., LTD.

This product includes software developed at
The Apache Software Foundation (http://www.apache.org/).

Portions of this software were developed at
Runtime Inc, copyright 2015.
```

### LVGL

```
MIT licence
Copyright (c) 2025 LVGL Kft

Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated
documentation files (the "Software"), to deal in the Software without restriction, including without limitation the
rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to permit
persons to whom the Software is furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all copies or substantial portions of the
Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE
WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR
COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR
OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
```

### joltwallet/esp_littlefs

```
Copyright 2020 Brian Pugh

Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated
documentation files (the "Software"), to deal in the Software without restriction, including without limitation the
rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to permit
persons to whom the Software is furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all copies or substantial portions of the
Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE
WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR
COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR
OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
```

### littlefs

```
Copyright (c) 2022, The littlefs authors.
Copyright (c) 2017, Arm Limited. All rights reserved.

Redistribution and use in source and binary forms, with or without modification,
are permitted provided that the following conditions are met:

-  Redistributions of source code must retain the above copyright notice, this
   list of conditions and the following disclaimer.
-  Redistributions in binary form must reproduce the above copyright notice, this
   list of conditions and the following disclaimer in the documentation and/or
   other materials provided with the distribution.
-  Neither the name of ARM nor the names of its contributors may be used to
   endorse or promote products derived from this software without specific prior
   written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND
ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED
WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR
ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES
(INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES;
LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON
ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
(INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS
SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
```

## 3. Fonts in the firmware image

None of these font files is in this repository. They are converted to bitmaps at build time.

| Font | Use | Licence | Text |
|---|---|---|---|
| Thmanyah Sans (Medium, Bold), © 2026 thmanyah Publishing and Distribution, Reserved Font Name "thmanyah" | Arabic text | thmanyah's Font License (proprietary; not redistributable) | Embedded in the compiled firmware as glyph bitmaps, generated at build time from the owner's licensed copy (the licence allows embedding "as part of a compiled, packaged, or obfuscated product"). The font files are never in this repository or in any release, and the glyphs cannot be extracted as a font. The official Arabic typeface of the panel. |
| Inter (Regular, Medium, Bold), © 2016 The Inter Project Authors | Large Latin text and digits | SIL Open Font License 1.1 | [licenses/Inter-OFL-1.1.txt](licenses/Inter-OFL-1.1.txt) |
| Montserrat (LVGL built-in sizes 14, 16, 20, 28), © 2011 The Montserrat Project Authors | Latin text, fallback | SIL Open Font License 1.1 | [licenses/Montserrat-OFL-1.1.txt](licenses/Montserrat-OFL-1.1.txt) |
| Font Awesome 5 Free symbols, merged into LVGL's built-in fonts, © Fonticons, Inc. | Interface symbols | Font: SIL OFL 1.1, icons: CC BY 4.0 | [licenses/FontAwesome5-Free.txt](licenses/FontAwesome5-Free.txt) |

## 4. Data

- **Arabic presentation forms:** `firmware/components/xbp_text/src/arabic_forms.inc` lists code points from the
  Unicode Standard (Arabic Presentation Forms-A and -B). Unicode data is under the Unicode License v3.

## 5. Not in the firmware

- **Host tools:** fontTools (MIT), freetype-py (BSD-3-Clause) and uharfbuzz (Apache-2.0), with FreeType (FTL) and
  HarfBuzz (MIT) inside them. They run only on the developer's PC (`tools/fonts/requirements.txt`).

## 6. Protocol references (facts, no code)

The xBloom protocol facts come from xbloom-py, Janczykkkko/xbloom-ble (MIT, © 2026 Janczykkkko) and
brAzzi64/xbloom-ble (MIT, © 2026 Bruno Azzinnari). No code from the two xbloom-ble projects is in this repository,
so their licences put no obligation on it. They are credited in [ACKNOWLEDGMENTS.md](ACKNOWLEDGMENTS.md).
