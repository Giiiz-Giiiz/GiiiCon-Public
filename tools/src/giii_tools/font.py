"""`giii asset font`: BDF bitmap fonts -> GFT1 (the device's compact font format).

GFT1 (little-endian):
  0  "GFT1"
  4  u8 version = 1, u8 cell height, u8 ascent, u8 flags = 0
  8  u32 glyph count, u32 bitmap bytes
  16 glyph table, sorted by code point: u32 (codepoint | advance << 24), u32 bitmap offset
     bitmaps: `height` rows of ceil(advance / 8) bytes, MSB = leftmost pixel

Glyphs are rendered into a cell of the font's height at their advance width,
so drawing never needs per-glyph bounding boxes. JIS X 0208 BDF encodings are
mapped to Unicode via EUC-JP.
"""

from __future__ import annotations

import struct
from dataclasses import dataclass
from pathlib import Path

from .common import Report


@dataclass
class Glyph:
    cp: int
    advance: int
    rows: list[int]  # height rows, bit (advance-1-x) set = pixel at x


@dataclass
class BdfFont:
    height: int
    ascent: int
    registry: str
    glyphs: list[tuple[int, int, int, int, int, int, list[int]]]  # enc, dw, w, h, xo, yo, bits


def parse_bdf(path: Path) -> BdfFont:
    lines = path.read_text(encoding="latin-1").splitlines()
    props: dict[str, str] = {}
    glyphs = []
    i = 0
    bbox_h = 0
    while i < len(lines):
        parts = lines[i].split()
        if not parts:
            i += 1
            continue
        key = parts[0]
        if key == "FONTBOUNDINGBOX":
            bbox_h = int(parts[2])
        elif key in ("FONT_ASCENT", "FONT_DESCENT", "CHARSET_REGISTRY", "PIXEL_SIZE"):
            props[key] = " ".join(parts[1:]).strip('"')
        elif key == "STARTCHAR":
            enc = dw = w = h = xo = yo = 0
            bits: list[int] = []
            i += 1
            while not lines[i].startswith("ENDCHAR"):
                p = lines[i].split()
                if p[0] == "ENCODING":
                    enc = int(p[1])
                elif p[0] == "DWIDTH":
                    dw = int(p[1])
                elif p[0] == "BBX":
                    w, h, xo, yo = (int(x) for x in p[1:5])
                elif p[0] == "BITMAP":
                    for _ in range(h):
                        i += 1
                        bits.append(int(lines[i].strip(), 16))
                i += 1
            glyphs.append((enc, dw, w, h, xo, yo, bits))
        i += 1
    ascent = int(props.get("FONT_ASCENT", bbox_h))
    height = ascent + int(props.get("FONT_DESCENT", 0))
    return BdfFont(height, ascent, props.get("CHARSET_REGISTRY", ""), glyphs)


def to_unicode(registry: str, enc: int) -> int | None:
    reg = registry.upper()
    if reg.startswith("ISO8859") or reg.startswith("ISO10646"):
        return enc if enc >= 0x20 and enc != 0x7F and not (0x80 <= enc < 0xA0) else None
    if reg.startswith("JISX0208"):
        try:
            ch = bytes([(enc >> 8) | 0x80, (enc & 0xFF) | 0x80]).decode("euc_jp")
        except UnicodeDecodeError:
            return None
        return ord(ch) if len(ch) == 1 else None
    raise ValueError(f"unsupported charset {registry}")


def jis_row(registry: str, enc: int) -> int:
    return enc >> 8 if registry.upper().startswith("JISX0208") else 0


SUBSETS = {
    # JIS X 0208 rows 1-8 (symbols, digits, Latin, kana, Greek, Cyrillic, box drawing)
    # and 16-47 (level-1 kanji): enough for the built-in UI and recovery screens.
    "jis1": lambda row: row == 0 or 0x21 <= row <= 0x28 or 0x30 <= row <= 0x4F,
    "all": lambda row: True,
}


def render(font: BdfFont, g: tuple, height: int, ascent: int) -> list[int]:
    _enc, dw, w, h, xo, yo, bits = g
    rows = [0] * height
    # BDF bitmap rows are padded to whole bytes, MSB first.
    pad = ((w + 7) // 8) * 8
    top = ascent - (yo + h)  # cell row of the glyph's first bitmap row
    for r, b in enumerate(bits):
        y = top + r
        if not 0 <= y < height:
            continue
        for x in range(w):
            if b >> (pad - 1 - x) & 1:
                cx = xo + x
                if 0 <= cx < dw:
                    rows[y] |= 1 << (dw - 1 - cx)
    return rows


def build(fonts: list[BdfFont], subset: str) -> tuple[bytes, int]:
    height = max(f.height for f in fonts)
    ascent = max(f.ascent for f in fonts)
    keep = SUBSETS[subset]
    glyphs: dict[int, Glyph] = {}
    for f in fonts:  # earlier fonts win (e.g. half-width ASCII over JIS full-width)
        for g in f.glyphs:
            cp = to_unicode(f.registry, g[0])
            if cp is None or cp in glyphs or not keep(jis_row(f.registry, g[0])):
                continue
            if g[1] <= 0 or g[1] > 32:
                continue
            glyphs[cp] = Glyph(cp, g[1], render(f, g, height, ascent))
    order = sorted(glyphs)
    table = bytearray()
    bitmaps = bytearray()
    for cp in order:
        gl = glyphs[cp]
        table += struct.pack("<II", cp | (gl.advance << 24), len(bitmaps))
        nbytes = (gl.advance + 7) // 8
        for row in gl.rows:
            v = row << (nbytes * 8 - gl.advance)
            bitmaps += v.to_bytes(nbytes, "big")
    header = b"GFT1" + bytes([1, height, ascent, 0]) + struct.pack("<II", len(order), len(bitmaps))
    return header + bytes(table) + bytes(bitmaps), len(order)


def convert(bdfs: list[Path], out: Path, subset: str) -> Report:
    r = Report("font")
    fonts = [parse_bdf(p) for p in bdfs]
    blob, n = build(fonts, subset)
    out.write_bytes(blob)
    r.note(f"wrote {out}: {n} glyphs, {len(blob)} bytes, height {fonts[0].height}")
    return r
