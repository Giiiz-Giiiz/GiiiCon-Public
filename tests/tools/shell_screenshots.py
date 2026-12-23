"""Export host Shell screenshots as PNG/PPM and a browsable contact sheet."""

from __future__ import annotations

import argparse
import html
import json
import struct
import zlib
from pathlib import Path

from giii_tools.shots import bmp_to_png


def bmp_to_ppm(data: bytes) -> bytes:
    """Preserve screenshot pixels, including BMP row direction and padding."""
    if data[:2] != b"BM" or struct.unpack_from("<H", data, 28)[0] != 24:
        raise ValueError("expected a 24-bit BMP screenshot")
    offset = struct.unpack_from("<I", data, 10)[0]
    width, height = struct.unpack_from("<ii", data, 18)
    if width <= 0 or height == 0:
        raise ValueError("invalid screenshot dimensions")
    stride = (width * 3 + 3) & ~3
    if len(data) < offset + stride * abs(height):
        raise ValueError("truncated BMP screenshot")
    pixels = bytearray()
    for y in range(abs(height)):
        source = y if height < 0 else abs(height) - 1 - y
        bgr = data[offset + source * stride : offset + source * stride + width * 3]
        rgb = bytearray(len(bgr))
        rgb[0::3], rgb[1::3], rgb[2::3] = bgr[2::3], bgr[1::3], bgr[0::3]
        pixels.extend(rgb)
    return f"P6\n{width} {abs(height)}\n255\n".encode() + pixels


def export(source: Path, output: Path) -> list[str]:
    output.mkdir(parents=True, exist_ok=True)
    names = []
    cards = []
    for bmp in sorted(source.glob("*.bmp")):
        data = bmp.read_bytes()
        (output / f"{bmp.stem}.png").write_bytes(bmp_to_png(data))
        (output / f"{bmp.stem}.ppm").write_bytes(bmp_to_ppm(data))
        name = html.escape(bmp.stem)
        cards.append(
            f'<figure><a href="{name}.png"><img src="{name}.png" '
            f'width="320" height="240" alt="{name}"></a><figcaption>{name}</figcaption></figure>'
        )
        names.append(bmp.stem)
    if not names:
        raise ValueError(f"no BMP screenshots in {source}")
    document = (
        '<!doctype html><html lang="en"><meta charset="utf-8">'
        "<title>Shell screenshots</title><style>body{background:#181818;color:#eee;"
        "font:14px system-ui;margin:24px}main{display:grid;grid-template-columns:"
        "repeat(auto-fit,320px);gap:24px}figure{margin:0}img{image-rendering:pixelated}"
        "figcaption{margin-top:8px;overflow-wrap:anywhere}</style>"
        f"<h1>Shell screenshots ({len(names)})</h1><main>"
        + "".join(cards)
        + "</main></html>"
    )
    (output / "index.html").write_text(document, encoding="utf-8")
    (output / "manifest.json").write_text(json.dumps(names, indent=2) + "\n")
    groups = {"overview": [n for n in names if not n.endswith(("-normal", "-large"))]}
    for language in ("ja", "en"):
        for size in ("normal", "large"):
            suffix = f"-{language}-{size}"
            groups[f"{language}-{size}"] = [n for n in names if n.endswith(suffix)]
    for group, members in groups.items():
        if members:
            contact_sheet(source, output / f"contact-{group}.png", members)
    return names


def contact_sheet(source: Path, destination: Path, names: list[str]) -> None:
    """Four columns at device resolution; manifest order identifies each tile."""
    width, height = 4 * 328, ((len(names) + 3) // 4) * 248
    pixels = bytearray([32]) * (width * height * 3)
    for index, name in enumerate(names):
        ppm = bmp_to_ppm((source / f"{name}.bmp").read_bytes())
        _, dimensions, _, rgb = ppm.split(b"\n", 3)
        image_width, image_height = map(int, dimensions.split())
        if (image_width, image_height) != (320, 240):
            raise ValueError(f"expected 320x240 screenshot: {name}")
        left, top = (index % 4) * 328 + 4, (index // 4) * 248 + 4
        for row in range(240):
            start = ((top + row) * width + left) * 3
            pixels[start : start + 320 * 3] = rgb[row * 960 : (row + 1) * 960]

    def chunk(kind: bytes, body: bytes) -> bytes:
        return (
            struct.pack(">I", len(body))
            + kind
            + body
            + struct.pack(">I", zlib.crc32(kind + body) & 0xFFFFFFFF)
        )

    rows = b"".join(
        b"\0" + pixels[y * width * 3 : (y + 1) * width * 3] for y in range(height)
    )
    image = (
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0))
        + chunk(b"IDAT", zlib.compress(rows, 9))
        + chunk(b"IEND", b"")
    )
    destination.write_bytes(image)
    destination.with_suffix(".json").write_text(json.dumps(names, indent=2) + "\n")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    names = export(args.source, args.output)
    print(f"Exported {len(names)} screenshots: {args.output / 'index.html'}")


if __name__ == "__main__":
    main()
