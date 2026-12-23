"""docs/os/shell.md lists every string the shell shows, as strings.h has it."""

import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def _strings() -> dict[str, tuple[str, str]]:
    src = (ROOT / "components/giii_shell/src/strings.h").read_text(encoding="utf-8")
    body = src.split("#define GIII_SHELL_STRINGS(X)", 1)[1].replace("\\\n", " ")
    lit = r'(?:\s*"(?:[^"\\]|\\.)*"\s*)+'
    out = {}
    for m in re.finditer(rf"X\((S_\w+),({lit}),({lit})\)", body):

        def join(g: str) -> str:
            return "".join(re.findall(r'"((?:[^"\\]|\\.)*)"', g)).replace("|", "\\|")

        out[m.group(1)] = (join(m.group(2)), join(m.group(3)))
    return out


def test_every_string_is_in_the_design_doc():
    strings = _strings()
    assert len(strings) == len(
        re.findall(
            r"X\(S_",
            (ROOT / "components/giii_shell/src/strings.h").read_text(encoding="utf-8"),
        )
    )
    doc = (ROOT / "docs/os/shell.md").read_text(encoding="utf-8")
    for sid, (ja, en) in strings.items():
        assert f"| `{sid}` | {ja} | {en} |" in doc, sid


def test_screenshots_in_the_doc_exist():
    doc = (ROOT / "docs/os/shell.md").read_text(encoding="utf-8")
    for png in re.findall(r"\]\((shell/[^)]+\.png)\)", doc):
        assert (ROOT / "docs/os" / png).is_file(), png


def test_bmp_to_png_keeps_pixels():
    import struct
    import zlib

    from giii_tools.shots import bmp_to_png

    # 2x2 bottom-up BMP: bottom row red, blue; top row green, white
    rows = [
        bytes([0, 0, 255, 255, 0, 0]) + b"\0\0",
        bytes([0, 255, 0, 255, 255, 255]) + b"\0\0",
    ]
    pix = b"".join(rows)
    head = b"BM" + struct.pack("<IHHI", 54 + len(pix), 0, 0, 54)
    info = struct.pack("<IiiHHIIiiII", 40, 2, 2, 1, 24, 0, len(pix), 0, 0, 0, 0)
    png = bmp_to_png(head + info + pix)
    assert png[:8] == b"\x89PNG\r\n\x1a\n"
    idat = png.index(b"IDAT")
    n = struct.unpack(">I", png[idat - 4 : idat])[0]
    raw = zlib.decompress(png[idat + 4 : idat + 4 + n])
    assert raw == b"\0" + bytes([0, 255, 0, 255, 255, 255]) + b"\0" + bytes(
        [255, 0, 0, 0, 0, 255]
    )


def test_every_string_fits_a_row():
    # giii_shell_row_t.title is 256 bytes; leave room for a "%s" expansion in notes
    for sid, (ja, en) in _strings().items():
        assert len(ja.encode()) < 240 and len(en.encode()) < 240, sid


def test_ppm_screenshot_export_preserves_row_order_and_rejects_truncation():
    import struct

    import pytest

    from shell_screenshots import bmp_to_ppm

    # One red bottom pixel and one blue top pixel, with padding in each BMP row.
    pixels = bytes([0, 0, 255, 0, 255, 0, 0, 0])
    header = b"BM" + struct.pack("<IHHI", 62, 0, 0, 54)
    info = struct.pack("<IiiHHIIiiII", 40, 1, 2, 1, 24, 0, 8, 0, 0, 0, 0)
    assert (
        bmp_to_ppm(header + info + pixels) == b"P6\n1 2\n255\n\x00\x00\xff\xff\x00\x00"
    )
    with pytest.raises(ValueError, match="truncated"):
        bmp_to_ppm(header + info + pixels[:-1])
