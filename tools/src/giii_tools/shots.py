"""BMP screenshots from the host tests (`build/host/shell-shots`) to PNG for the docs."""

from __future__ import annotations

import struct
import zlib
from pathlib import Path


def bmp_to_png(data: bytes) -> bytes:
    """24-bit bottom-up BMP (what tests/host/test_shell.c writes) to an RGB PNG."""
    if data[:2] != b"BM" or struct.unpack_from("<H", data, 28)[0] != 24:
        raise ValueError("not a 24-bit BMP")
    off = struct.unpack_from("<I", data, 10)[0]
    w, h = struct.unpack_from("<ii", data, 18)
    stride = (w * 3 + 3) & ~3
    rows = []
    for y in range(abs(h)):
        src = y if h < 0 else abs(h) - 1 - y
        bgr = data[off + src * stride : off + src * stride + w * 3]
        rgb = bytearray(len(bgr))
        rgb[0::3], rgb[1::3], rgb[2::3] = bgr[2::3], bgr[1::3], bgr[0::3]
        rows.append(b"\0" + bytes(rgb))

    def chunk(kind: bytes, body: bytes) -> bytes:
        crc = zlib.crc32(kind + body) & 0xFFFFFFFF
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", crc)

    ihdr = struct.pack(">IIBBBBB", w, abs(h), 8, 2, 0, 0, 0)
    return (
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", ihdr)
        + chunk(b"IDAT", zlib.compress(b"".join(rows), 9))
        + chunk(b"IEND", b"")
    )


def convert(src: Path, out: Path) -> list[Path]:
    out.mkdir(parents=True, exist_ok=True)
    done = []
    for bmp in sorted(src.glob("*.bmp")):
        dst = out / (bmp.stem + ".png")
        dst.write_bytes(bmp_to_png(bmp.read_bytes()))
        done.append(dst)
    return done
