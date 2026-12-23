"""`giii theme`: check and preview themes on the PC (#23), without a firmware build.

    giii theme lint examples/themes/retro            # schema + the device's own checks
    giii theme preview examples/themes/retro --out preview/

The device-side rules (contrast, ranges, asset decoding and budgets) live in C
(components/giii_theme); this tool runs them through build/host/giii_theme_check, so a theme
that passes here loads on the device. The JSON schema (sdk/schema/theme.schema.json) is for
editors and catches typos first.
"""

from __future__ import annotations

import subprocess
from pathlib import Path

from . import shots
from .common import Report, load_json, repo_root
from .schema import errors_for, validator

SCHEMA = Path("sdk/schema/theme.schema.json")


def _checker(root: Path) -> Path | None:
    p = root / "build" / "host" / "giii_theme_check"
    return p if p.is_file() else None


def lint(theme_dir: Path, root: Path | None = None) -> Report:
    root = root or repo_root()
    r = Report(f"theme {theme_dir.name}")
    tj = theme_dir / "theme.json"
    if not tj.is_file():
        r.error(f"{tj} is missing")
        return r
    for e in errors_for(validator(root, SCHEMA), tj):
        r.error(f"theme.json {e}")
    mf = theme_dir / "manifest.json"
    if mf.is_file() and load_json(mf).get("type") != "theme":
        r.error("manifest.json: type must be theme")
    if mf.is_file() and ("runtime" in load_json(mf) or "entry" in load_json(mf)):
        r.error("manifest.json: a theme has no runtime or entry (behaviour belongs in a widget)")
    exe = _checker(root)
    if exe is None:
        r.warn(
            "build/host/giii_theme_check not built: contrast and assets not checked "
            "(cmake --build build/host --target giii_theme_check)"
        )
        return r
    p = subprocess.run([str(exe), str(theme_dir)], capture_output=True, text=True)
    for line in (p.stdout + p.stderr).splitlines():
        if line.startswith("error: "):
            r.error(line[7:])
        elif line.startswith("warning: "):
            r.warn(line[9:])
        elif line.startswith("ok: "):
            r.note(line[4:])
    if p.returncode != 0 and not r.errors:
        r.error(f"giii_theme_check failed ({p.returncode})")
    return r


def preview(theme_dir: Path, out: Path, root: Path | None = None) -> Report:
    root = root or repo_root()
    r = lint(theme_dir, root)
    exe = _checker(root)
    if r.errors or exe is None:
        return r
    bmp = out / "bmp"
    subprocess.run(
        [str(exe), str(theme_dir), "--preview", str(bmp)], check=True, capture_output=True
    )
    done = shots.convert(bmp, out)
    r.note(f"{len(done)} preview screens in {out}")
    return r
