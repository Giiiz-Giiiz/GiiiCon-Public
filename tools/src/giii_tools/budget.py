"""`giii budget`: fail when a firmware build exceeds its Flash / RAM budget.

Inputs come from the build directory: project_description.json, the app binary,
the partition table CSV and an esp-idf-size `json2` report (produced by
`giii fw build`, or by `python -m esp_idf_size --format json2 <map>`).
"""

from __future__ import annotations

import csv
import io
from pathlib import Path
from typing import Any

from .common import Report, load_json, repo_root


def parse_size(value: str) -> int:
    value = value.strip()
    mult = 1
    if value[-1:].upper() in ("K", "M"):
        mult = 1024 if value[-1].upper() == "K" else 1024 * 1024
        value = value[:-1]
    return int(value, 0) * mult


def app_partitions(partitions_csv: Path) -> list[tuple[str, int]]:
    rows = []
    lines = [
        ln
        for ln in partitions_csv.read_text().splitlines()
        if ln.strip() and not ln.lstrip().startswith("#")
    ]
    for row in csv.reader(io.StringIO("\n".join(lines))):
        row = [c.strip() for c in row]
        if len(row) >= 5 and row[1] == "app":
            rows.append((row[0], parse_size(row[4])))
    return rows


def size_layout(size_json: dict[str, Any]) -> dict[str, dict[str, int]]:
    return {seg["name"]: seg for seg in size_json.get("layout", [])}


def check(
    build_dir: Path, profile: str, size_json_path: Path | None = None, root: Path | None = None
) -> tuple[Report, dict[str, Any]]:
    root = root or repo_root()
    r = Report(f"budget:{profile}")
    budget = load_json(root / "firmware" / "budget.json")
    limits = budget["profiles"].get(profile)
    if limits is None:
        r.error(f"no budget defined for profile {profile!r} in firmware/budget.json")
        return r, {}

    desc = load_json(build_dir / "project_description.json")
    app_bin = build_dir / desc["app_bin"]
    bin_size = app_bin.stat().st_size
    parts = app_partitions(root / "firmware" / "partitions.csv")
    if not parts:
        r.error("partitions.csv has no app partition")
        return r, {}
    smallest_name, smallest = min(parts, key=lambda p: p[1])
    summary: dict[str, Any] = {
        "profile": profile,
        "app_bin_bytes": bin_size,
        "smallest_app_partition": {"name": smallest_name, "bytes": smallest},
    }

    max_fill = budget["app_partition_max_fill"]
    if bin_size > smallest * max_fill:
        r.error(
            f"app binary {bin_size} B exceeds {max_fill:.0%} of {smallest_name} "
            f"({smallest} B); OTA needs headroom"
        )
    if bin_size > limits["app_bin_max_bytes"]:
        r.error(f"app binary {bin_size} B exceeds budget {limits['app_bin_max_bytes']} B")
    r.note(
        f"app binary {bin_size} B / budget {limits['app_bin_max_bytes']} B / partition {smallest} B"
    )

    size_json_path = size_json_path or build_dir / "size.json"
    if not size_json_path.is_file():
        r.error(f"{size_json_path} missing; run `giii fw build` or esp_idf_size --format json2")
        return r, summary
    layout = size_layout(load_json(size_json_path))
    diram = layout.get("DIRAM")
    if diram is None:
        r.error("size report has no DIRAM segment")
    else:
        summary["diram_static_bytes"] = diram["used"]
        summary["diram_total_bytes"] = diram["total"]
        if diram["used"] > limits["diram_static_max_bytes"]:
            r.error(
                f"static DIRAM {diram['used']} B exceeds budget "
                f"{limits['diram_static_max_bytes']} B"
            )
        r.note(
            f"static DIRAM {diram['used']} B / budget {limits['diram_static_max_bytes']} B "
            f"/ total {diram['total']} B"
        )
    summary["segments"] = {k: v.get("used") for k, v in layout.items()}
    return r, summary
