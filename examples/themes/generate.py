"""Regenerates the sample themes' images and sounds (#23).

    uv run --project tools python examples/themes/generate.py

Everything is drawn here from code, so the samples carry no third-party artwork. The fonts
come from examples/themes/build-fonts.sh (Shinonome, public domain; see FONTS.json).
"""

from __future__ import annotations

import math
import struct
from pathlib import Path

HERE = Path(__file__).parent


def bmp24(w: int, h: int, pixel) -> bytes:
    stride = (w * 3 + 3) & ~3
    rows = bytearray()
    for y in range(h - 1, -1, -1):  # bottom-up
        row = bytearray()
        for x in range(w):
            r, g, b = pixel(x, y)
            row += bytes((b, g, r))
        rows += row + bytes(stride - len(row))
    head = struct.pack("<2sIHHI", b"BM", 54 + len(rows), 0, 0, 54)
    info = struct.pack("<IiiHHIIiiII", 40, w, h, 1, 24, 0, len(rows), 2835, 2835, 0, 0)
    return head + info + bytes(rows)


def wav(samples: list[int], rate: int = 16000) -> bytes:
    data = b"".join(struct.pack("<h", s) for s in samples)
    fmt = struct.pack("<HHIIHH", 1, 1, rate, rate * 2, 2, 16)
    return (
        b"RIFF"
        + struct.pack("<I", 36 + len(data))
        + b"WAVEfmt "
        + struct.pack("<I", 16)
        + fmt
        + b"data"
        + struct.pack("<I", len(data))
        + data
    )


def blip(freq: float, ms: int, square: bool, rate: int = 16000) -> list[int]:
    n = rate * ms // 1000
    out = []
    for i in range(n):
        env = 1.0 - i / n
        ph = math.sin(2 * math.pi * freq * i / rate)
        v = (1.0 if ph >= 0 else -1.0) if square else ph
        out.append(int(6000 * env * v))
    return out


MAGENTA = (255, 0, 255)  # transparent in icons


def retro() -> None:
    d = HERE / "retro"
    (d / "images").mkdir(parents=True, exist_ok=True)
    (d / "sounds").mkdir(parents=True, exist_ok=True)

    def wall(x: int, y: int) -> tuple[int, int, int]:
        # warm sunset bands with scanlines, like an old TV
        band = (y * 6) // 240
        base = [
            (60, 24, 10),
            (84, 34, 12),
            (110, 46, 14),
            (140, 60, 16),
            (96, 40, 14),
            (54, 22, 10),
        ][band]
        if y % 2:
            return tuple(c * 3 // 4 for c in base)
        return base

    (d / "images" / "wallpaper.bmp").write_bytes(bmp24(320, 240, wall))

    def cart(x: int, y: int) -> tuple[int, int, int]:
        # a game cartridge, 32 x 32 pixel art
        if not (6 <= x < 26 and 2 <= y < 30) or (y < 6 and (x < 9 or x > 22)):
            return MAGENTA
        if 10 <= x < 22 and 8 <= y < 20:
            return (255, 136, 0) if (x + y) % 4 else (255, 190, 90)
        if y >= 26 and x % 3 == 0:
            return (200, 170, 60)
        return (80, 70, 90)

    (d / "images" / "app.bmp").write_bytes(bmp24(32, 32, cart))
    (d / "sounds" / "tap.wav").write_bytes(wav(blip(1320, 30, True)))
    (d / "sounds" / "back.wav").write_bytes(wav(blip(660, 40, True)))
    (d / "sounds" / "notify.wav").write_bytes(
        wav(blip(990, 60, True) + blip(1320, 80, True))
    )


def large() -> None:
    d = HERE / "large"
    (d / "images").mkdir(parents=True, exist_ok=True)

    def icon(x: int, y: int) -> tuple[int, int, int]:
        # a plain, high-contrast play symbol: easy to see from far away
        cx, cy = x - 20, y - 20
        if cx * cx + cy * cy > 19 * 19:
            return MAGENTA
        if -7 <= cx <= 9 and abs(cy) <= (9 - cx) * 0.6 + 0.5 and cx >= -7:
            return (0, 0, 0)
        return (255, 195, 0)

    (d / "images" / "app.bmp").write_bytes(bmp24(40, 40, icon))


if __name__ == "__main__":
    retro()
    large()
