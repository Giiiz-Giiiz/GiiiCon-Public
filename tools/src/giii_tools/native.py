"""Native app ABI (#11): the symbol list and the hashes apps carry in their .giii.abi note."""

from __future__ import annotations

import hashlib
from pathlib import Path

from .common import Report, repo_root

SYMBOLS = Path("sdk/native/symbols.txt")
HEADER = Path("sdk/native/include/giii_native_symbols.h")


def parse(text: str) -> dict[str, list[str]]:
    """{"1.0": [...], "expert": [...]}: each minor version lists all of its symbols."""
    sections: dict[str, list[str]] = {}
    cur: list[str] | None = None
    for raw in text.splitlines():
        line = raw.split("#", 1)[0].strip()
        if not line:
            continue
        if line.startswith("[") and line.endswith("]"):
            cur = sections.setdefault(line[1:-1], [])
            continue
        if cur is None:
            raise ValueError(f"symbol {line} before any [version]")
        if line in cur:
            raise ValueError(f"{line} listed twice")
        cur.append(line)
    return sections


def versions(sections: dict[str, list[str]]) -> dict[str, list[str]]:
    """Cumulative lists: minor n has every symbol of the minors before it."""
    out: dict[str, list[str]] = {}
    done: list[str] = []
    for name in sorted(
        (k for k in sections if k != "expert"), key=lambda v: tuple(map(int, v.split(".")))
    ):
        done = done + sections[name]
        out[name] = list(done)
    return out


def digest(names: list[str]) -> bytes:
    return hashlib.sha256("".join(n + "\n" for n in names).encode()).digest()[:16]


def header_text(sections: dict[str, list[str]]) -> str:
    lines = [
        "/* Generated from sdk/native/symbols.txt by `giii native symbols`; do not edit. */",
        "#pragma once",
        "",
        "/* clang-format off */",
    ]
    for ver, names in versions(sections).items():
        macro = "GIII_NATIVE_SYMBOLS_" + ver.replace(".", "_")
        body = ", ".join(f"0x{b:02x}" for b in digest(names))
        lines.append(f"#define {macro} {{{body}}}")
    lines.append("/* clang-format on */")
    lines.append("")
    return "\n".join(lines)


def symbols(check: bool) -> Report:
    r = Report("native")
    root = repo_root()
    try:
        sections = parse((root / SYMBOLS).read_text())
    except ValueError as e:
        r.error(f"{SYMBOLS}: {e}")
        return r
    text = header_text(sections)
    path = root / HEADER
    if check:
        if not path.is_file() or path.read_text() != text:
            r.error(f"{HEADER} is out of date: run `giii native symbols`")
        else:
            r.note(f"{HEADER} matches {SYMBOLS}")
    else:
        path.write_text(text)
        r.note(f"wrote {HEADER}")
    for ver, names in versions(sections).items():
        r.note(f"ABI {ver}: {len(names)} symbols, hash {digest(names).hex()}")
    return r
