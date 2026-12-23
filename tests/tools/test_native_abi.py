"""The native ABI (#11): sdk/native/symbols.txt, its generated header and the device table."""

import re
from pathlib import Path

from giii_tools import native

ROOT = Path(__file__).resolve().parents[2]


def test_header_is_generated_from_the_list():
    assert native.symbols(check=True).ok


def test_device_table_is_the_list_in_order():
    sections = native.parse((ROOT / native.SYMBOLS).read_text())
    src = (ROOT / "components/giii_native/src/runtime.c").read_text()
    table = src[src.index("k_exports[] = {") :]
    table = table[: table.index("};")]
    rows = re.findall(r"\b([FX])\((\w+), \w+\)", table)
    core = [n for k, n in rows if k == "F"]
    expert = [n for k, n in rows if k == "X"]
    assert core == native.versions(sections)["1.0"]
    assert expert == sections["expert"]


def test_minors_only_append():
    text = "[1.0]\na\nb\n[1.1]\nc\n"
    v = native.versions(native.parse(text))
    assert v["1.0"] == ["a", "b"] and v["1.1"] == ["a", "b", "c"]
    assert native.digest(v["1.0"]) != native.digest(v["1.1"])
