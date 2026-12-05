"""Generates the panel's LVGL bitmap fonts (8 bpp, static: blended straight from flash) from Thmanyah Sans and Inter.


    python -I tools/fonts/gen_fonts.py --thmanyah DIR --inter DIR [--out DIR]

    DIR: folders on the builder's own machine (or THMANYAH_DIR / INTER_DIR). No path is built in, and every file
    must match tools/fonts/inputs.sha256.

Why a generator of our own:
- Thmanyah's Arabic forms are reachable only through OpenType substitutions. Its isolated forms and lam-alef have
  no usable presentation-form code points, so a code-point converter (lv_font_conv) cannot produce them.
- Here HarfBuzz shapes each letter in its real joining context (alone, initial, medial, final, lam-alef).
- FreeType rasterizes the resulting glyphs, composited at HarfBuzz's positions.
- The result is stored under the standard presentation-form code point that xbp_text::shape() emits.
- The panel then needs no shaping engine and no runtime rasterizer: drawing a glyph is a bitmap copy.

Marks (fatha, shadda, ...) are stored centred on 0 with no advance. The runtime hook (xbp_text font_hook.c)
centres them over the glyph that follows them in drawing order, which is their base after LVGL's RTL reversal.

The font files are private (licence of the owner's copy): the output goes to firmware/fonts-private, which git
ignores, and is rebuilt from the files on this machine.
"""
import argparse
import os
import re
import sys

import freetype
import uharfbuzz as hb

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
FORMS_INC = os.path.join(ROOT, "firmware", "components", "xbp_text", "src", "arabic_forms.inc")

TATWEEL = "\u0640"
CTX = "\u0628"  # beh: the joining context for letter forms (see recipes())
MARKS = list(range(0x064B, 0x0653)) + [0x0670]
SHADDA_COMBOS = {0xFC5E: "\u0651\u064C", 0xFC5F: "\u0651\u064D", 0xFC60: "\u0651\u064E", 0xFC61: "\u0651\u064F",
                 0xFC62: "\u0651\u0650", 0xFC63: "\u0651\u0670"}
LAM_ALEF = {0xFEF5: "\u0622", 0xFEF7: "\u0623", 0xFEF9: "\u0625", 0xFEFB: "\u0627"}  # +1 = final form
ZERO_WIDTH = [0x061C, 0x200B, 0x200C, 0x200D, 0x200E, 0x200F, 0x202A, 0x202B, 0x202C, 0x202D, 0x202E, 0x2066, 0x2067, 0x2068, 0x2069]
LATIN = list(range(0x20, 0x7F)) + [0xA0, 0xB0, 0xB7, 0xD7, 0x2013, 0x2014, 0x2018, 0x2019, 0x201C, 0x201D,
                                   0x2022, 0x2026]
ARABIC_MISC = [0x060C, 0x061B, 0x061F, 0x0640, 0x066A, 0x066B, 0x066C, 0x066D] + list(range(0x0660, 0x066A)) + \
    list(range(0x06F0, 0x06FA))

FONTS = [  # name, family, file, pixel size, character set
    ("th_m20", "thmanyah", "thmanyahsans-Medium.otf", 20, "all"),
    ("th_m22", "thmanyah", "thmanyahsans-Medium.otf", 22, "all"),
    ("th_m26", "thmanyah", "thmanyahsans-Medium.otf", 26, "all"),
    ("th_b26", "thmanyah", "thmanyahsans-Bold.otf", 26, "all"),
    ("th_b32", "thmanyah", "thmanyahsans-Bold.otf", 32, "all"),
    ("th_b40", "thmanyah", "thmanyahsans-Bold.otf", 40, "all"),
    ("in_r44", "inter", "Inter-Regular.ttf", 44, "ascii"),
    ("in_m64", "inter", "Inter-Medium.ttf", 64, "ascii"),
    ("in_b120", "inter", "Inter-Bold.ttf", 120, "digits"),  # N3: the pour count on the recipe screen's card
]


def read_forms():
    rows = []
    for line in open(FORMS_INC, encoding="utf-8"):
        m = re.match(r"\s*\{(0x[0-9A-Fa-f]+),\s*(0x[0-9A-Fa-f]+|0),\s*(0x[0-9A-Fa-f]+|0),\s*(0x[0-9A-Fa-f]+|0),"
                     r"\s*(0x[0-9A-Fa-f]+|0)\}", line)
        if m:
            rows.append([int(x, 16) if x != "0" else 0 for x in m.groups()])
    assert len(rows) > 30, "arabic_forms.inc not parsed"
    return rows


def recipes(charset):
    """code point -> (text to shape, which glyphs to keep: 'all' | set of cluster indexes | 'marks')"""
    r = {}
    for cp in LATIN:
        r[cp] = (chr(cp), "all")
    if charset == "digits":
        return {cp: (chr(cp), "all") for cp in range(0x30, 0x3A)}
    if charset == "ascii":
        return r
    for cp in ARABIC_MISC:
        r[cp] = (chr(cp), "all")
    # Joining context: a real letter (beh), not tatweel. Thmanyah's uniFExx glyphs, which HarfBuzz returns next to
    # tatweel, are partly placeholders (final yeh without its dots, found 2026-11-18). Next to a letter, the font's
    # contextual alternates give its designed forms (for example yehAr.fina.calt2).
    for base, isol, fina, init, medi in read_forms():
        b = chr(base)
        r[base] = (b, {0})
        r[isol] = (b, {0})
        if fina:
            r[fina] = (CTX + b, {1})
        if init:
            r[init] = (b + CTX, {0})
        if medi:
            r[medi] = (CTX + b + CTX, {1})
    for cp, alef in LAM_ALEF.items():
        r[cp] = ("\u0644" + alef, {0, 1})
        r[cp + 1] = (CTX + "\u0644" + alef, {1, 2})
    for cp in MARKS:
        r[cp] = (TATWEEL + chr(cp), "marks")
    for cp, s in SHADDA_COMBOS.items():
        r[cp] = (TATWEEL + s, "marks")
    for cp in ZERO_WIDTH:
        r[cp] = ("", "none")
    return r


class Renderer:
    def __init__(self, path, size):
        data = open(path, "rb").read()
        self.hb_font = hb.Font(hb.Face(data))
        self.upem = self.hb_font.face.upem
        self.ft = freetype.Face(path)
        self.ft.set_pixel_sizes(0, size)
        self.scale = size / self.upem
        self.tatweel_gid = self.hb_font.get_nominal_glyph(0x0640)

    def shape(self, text):
        b = hb.Buffer()
        b.add_str(text)
        b.guess_segment_properties()
        hb.shape(self.hb_font, b, {})
        return list(zip(b.glyph_infos, b.glyph_positions))

    def glyph_bitmap(self, gid):
        self.ft.load_glyph(gid, freetype.FT_LOAD_DEFAULT | freetype.FT_LOAD_TARGET_LIGHT)
        self.ft.glyph.render(freetype.FT_RENDER_MODE_NORMAL)
        g = self.ft.glyph
        bm = g.bitmap
        rows = [bytes(bm.buffer[y * bm.pitch:y * bm.pitch + bm.width]) for y in range(bm.rows)]
        return g.bitmap_left, g.bitmap_top, bm.width, bm.rows, rows

    def render(self, text, keep):
        """-> (advance px, left, bottom, w, h, alpha rows) with x relative to the pen, y up from the baseline."""
        if keep == "none":
            return 0.0, 0, 0, 0, 0, []
        shaped = self.shape(text)
        pen = 0.0
        parts = []
        adv = 0.0
        tat_center = None
        for info, pos in shaped:  # visual order, left to right
            x = pen + pos.x_offset * self.scale
            y = pos.y_offset * self.scale
            take = keep == "all" or (keep == "marks" and info.codepoint != self.tatweel_gid) or \
                (isinstance(keep, set) and info.cluster in keep)
            if keep == "marks" and info.codepoint == self.tatweel_gid:
                tat_center = pen + pos.x_advance * self.scale / 2
            if take:
                parts.append((info.codepoint, x, y))
                if keep != "marks":
                    adv += pos.x_advance * self.scale
            pen += pos.x_advance * self.scale
        if keep == "marks":  # centred on 0, no advance
            shift = -(tat_center or 0.0)
            parts = [(g, x + shift, y) for g, x, y in parts]
            adv = 0.0
        elif isinstance(keep, set) and parts:  # the kept glyphs start at the pen
            x0 = min(x for _, x, _ in parts)
            parts = [(g, x - x0, y) for g, x, y in parts]
        # composite
        pieces = []
        for gid, x, y in parts:
            l, t, w, h, rows = self.glyph_bitmap(gid)
            if w and h:
                pieces.append((int(round(x)) + l, int(round(y)) + t, w, h, rows))
        if not pieces:
            return adv, 0, 0, 0, 0, []
        left = min(p[0] for p in pieces)
        right = max(p[0] + p[2] for p in pieces)
        top = max(p[1] for p in pieces)
        bottom = min(p[1] - p[3] for p in pieces)
        W, H = right - left, top - bottom
        canvas = [bytearray(W) for _ in range(H)]
        for px, pt, w, h, rows in pieces:
            for yy in range(h):
                row = canvas[top - pt + yy]
                src = rows[yy]
                for xx in range(w):
                    v = src[xx]
                    if v > row[px - left + xx]:
                        row[px - left + xx] = v
        return adv, left, bottom, W, H, canvas


def pack4(rows):
    """4 bpp, rows concatenated without padding, high nibble first (LVGL plain format)."""
    out = bytearray()
    nib = []
    for row in rows:
        for v in row:
            nib.append(v >> 4)
    if len(nib) % 2:
        nib.append(0)
    for i in range(0, len(nib), 2):
        out.append((nib[i] << 4) | nib[i + 1])
    return out


def check_input(path):
    """Refuses a font file whose SHA-256 is not listed in inputs.sha256 (reproducible glyphs)."""
    import hashlib
    want = {}
    for line in open(os.path.join(HERE, "inputs.sha256"), encoding="utf-8"):
        if line.strip() and not line.startswith("#"):
            h, n = line.split()
            want[n] = h
    got = hashlib.sha256(open(path, "rb").read()).hexdigest()
    name = os.path.basename(path)
    if want.get(name) != got:
        sys.exit(f"refused: {name} has SHA-256 {got}, expected {want.get(name)} (tools/fonts/inputs.sha256)")


def generate(name, path, size, charset, out_dir):
    check_input(path)
    r = Renderer(path, size)
    table = recipes(charset)
    cps = sorted(table)
    bitmap = bytearray()
    dscs = []
    for cp in cps:
        text, keep = table[cp]
        adv, left, bottom, w, h, rows = r.render(text, keep)
        assert w <= 255 and h <= 255 and -128 <= left <= 127 and -128 <= bottom <= 127, (name, hex(cp), w, h)
        # Advance rounded to the nearest whole pixel, as Rev 3 drew Thmanyah (stb_truetype). Stored in sixteenths, a
        # space of 5.478 px became 5.5, which LVGL rounds up to 6: a recipe info line came out 22 px wider than the
        # approved screen. (Truncating instead made all text narrower; both measured 2026-11-18.)
        dscs.append((len(bitmap), int(round(adv)) * 16, w, h, left, bottom))
        bitmap += b"".join(bytes(r) for r in rows)  # 8 bpp, rows packed (stride = width, set by the glyph hook)
        assert len(bitmap) < (1 << 20), "font over 1 MB (LVGL bitmap_index limit)"
    asc = r.hb_font.face.upem  # line metrics from the font's own ascender/descender
    ext = r.hb_font.get_font_extents("ltr")
    ascender, descender = ext.ascender * r.scale, -ext.descender * r.scale
    line_height = int(round(ascender + descender))
    base_line = int(round(descender))
    if charset == "all":
        # The approved Rev 3 metrics: an eighth of the line height added below the baseline, so a label leaves room
        # for a kasra under a deep letter (Rev 3 UI, Thmanyah fonts). Keeps every text position as approved.
        extra = line_height // 8
        base_line += extra
        line_height += extra
    first = cps[0]
    offs = [cp - first for cp in cps]
    assert max(offs) < 65536
    c = []
    c.append(f"// Generated by tools/fonts/gen_fonts.py from {os.path.basename(path)} at {size} px. Do not edit.")
    c.append("// Private: derived from the owner's licensed font files; never committed (see .gitignore).")
    c.append('#include "lvgl.h"')
    c.append("bool xbp_font_glyph_dsc(const lv_font_t *f, lv_font_glyph_dsc_t *d, uint32_t letter, uint32_t next);")
    c.append("static const uint8_t glyph_bitmap[] = {")
    for i in range(0, len(bitmap), 24):
        c.append("  " + ",".join(f"0x{b:02x}" for b in bitmap[i:i + 24]) + ",")
    c.append("};")
    c.append("static const lv_font_fmt_txt_glyph_dsc_t glyph_dsc[] = {")
    c.append("  {.bitmap_index = 0, .adv_w = 0, .box_w = 0, .box_h = 0, .ofs_x = 0, .ofs_y = 0},")
    for bi, aw, w, h, l, b in dscs:
        c.append(f"  {{.bitmap_index = {bi}, .adv_w = {aw}, .box_w = {w}, .box_h = {h}, .ofs_x = {l}, .ofs_y = {b}}},")
    c.append("};")
    c.append("static const uint16_t unicode_list[] = {")
    for i in range(0, len(offs), 12):
        c.append("  " + ",".join(f"0x{o:04x}" for o in offs[i:i + 12]) + ",")
    c.append("};")
    c.append("static const lv_font_fmt_txt_cmap_t cmaps[] = {")
    c.append(f"  {{.range_start = 0x{first:x}, .range_length = {offs[-1] + 1}, .glyph_id_start = 1, "
             f".unicode_list = unicode_list, .glyph_id_ofs_list = NULL, .list_length = {len(offs)}, "
             f".type = LV_FONT_FMT_TXT_CMAP_SPARSE_TINY}},")
    c.append("};")
    c.append("static const lv_font_fmt_txt_dsc_t font_dsc = {.glyph_bitmap = glyph_bitmap, .glyph_dsc = glyph_dsc, "
             ".cmaps = cmaps, .kern_dsc = NULL, .kern_scale = 0, .cmap_num = 1, .bpp = 8, .kern_classes = 0, "
             ".bitmap_format = 0};")
    c.append(f"const lv_font_t {name} = {{.get_glyph_dsc = xbp_font_glyph_dsc, .get_glyph_bitmap = "
             f"lv_font_get_bitmap_fmt_txt, .line_height = {line_height}, .base_line = {base_line}, "
             f".subpx = LV_FONT_SUBPX_NONE, .underline_position = -2, .underline_thickness = 1, .dsc = &font_dsc, "
             f".static_bitmap = 1, .fallback = NULL, .user_data = NULL}};")
    os.makedirs(out_dir, exist_ok=True)
    open(os.path.join(out_dir, name + ".c"), "w", encoding="utf-8", newline="\n").write("\n".join(c) + "\n")
    return len(cps), len(bitmap), line_height


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--thmanyah", default=os.environ.get("THMANYAH_DIR"),
                    help="folder with thmanyahsans-Medium.otf and thmanyahsans-Bold.otf (or THMANYAH_DIR)")
    ap.add_argument("--inter", default=os.environ.get("INTER_DIR"),
                    help="folder with Inter-Regular.ttf, Inter-Medium.ttf and Inter-Bold.ttf from Inter 4.1 (or INTER_DIR)")
    ap.add_argument("--out", default=os.path.join(ROOT, "firmware", "fonts-private"))
    a = ap.parse_args()
    if not a.thmanyah or not a.inter:
        ap.error("name the font folders: --thmanyah DIR --inter DIR (or THMANYAH_DIR / INTER_DIR); see tools/fonts/README.md")
    total = 0
    for name, fam, fname, size, charset in FONTS:
        path = os.path.join(a.thmanyah if fam == "thmanyah" else a.inter, fname)
        n, nbytes, lh = generate(name, path, size, charset, a.out)
        total += nbytes
        print(f"{name}: {n} glyphs, {nbytes} bitmap bytes, line height {lh}")
    print(f"total bitmap bytes {total}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
