"""`giii measure`: turn raw device logs into JSON / CSV measurement results.

The firmware's measurement harness (components/giii_measure) prints lines
starting with "GIIIMEAS ". A run directory always keeps the untouched raw log
next to the parsed results, plus the conditions the operator recorded.

  measurements/<run-id>/raw.log        exactly what the device printed
  measurements/<run-id>/results.json   run metadata + every parsed record
  measurements/<run-id>/results.csv    flat table (one record per row)
"""

from __future__ import annotations

import csv
import json
import time
from pathlib import Path
from typing import Any

PREFIX = "GIIIMEAS "
SCHEMA_VERSION = 1
CSV_COLUMNS = ["suite", "seq", "t_us", "kind", "name", "label", "value", "unit", "pass", "detail"]


def parse_lines(lines: list[str]) -> tuple[list[dict[str, Any]], list[str]]:
    records: list[dict[str, Any]] = []
    problems: list[str] = []
    for lineno, raw in enumerate(lines, 1):
        idx = raw.find(PREFIX)
        if idx < 0:
            continue
        payload = raw[idx + len(PREFIX) :].strip()
        try:
            rec = json.loads(payload)
        except json.JSONDecodeError as e:
            problems.append(f"line {lineno}: unparsable record ({e.msg})")
            continue
        if rec.get("v") != SCHEMA_VERSION:
            problems.append(f"line {lineno}: unsupported schema version {rec.get('v')}")
            continue
        rec["_line"] = lineno
        records.append(rec)
    return records, problems


def summarise(records: list[dict[str, Any]], problems: list[str]) -> dict[str, Any]:
    results = [r for r in records if r["kind"] == "result"]
    ends = [r for r in records if r["kind"] == "end"]
    meta = next((r for r in records if r["kind"] == "meta"), None)
    suites = sorted({r["suite"] for r in records})
    complete = {s: any(e["suite"] == s for e in ends) for s in suites}
    failed = [r["name"] for r in results if not r.get("pass")]
    return {
        "build": {k: meta[k] for k in meta if k not in ("v", "seq", "t_us", "kind", "_line")}
        if meta
        else None,
        "suites": complete,
        "results": {"total": len(results), "failed": failed},
        "parse_problems": problems,
        "verdict": "fail"
        if failed or problems or not meta or not all(complete.values())
        else "pass",
    }


ENVIRONMENTS = ("hardware", "qemu", "host")


def write_run(
    raw_text: str, out_dir: Path, conditions: dict[str, Any], environment: str = "hardware"
) -> dict[str, Any]:
    if environment not in ENVIRONMENTS:
        raise ValueError(f"unknown environment {environment!r}")
    out_dir.mkdir(parents=True, exist_ok=True)
    (out_dir / "raw.log").write_text(raw_text)
    records, problems = parse_lines(raw_text.splitlines())
    summary = summarise(records, problems)
    doc = {
        "schema": SCHEMA_VERSION,
        "run_id": out_dir.name,
        "environment": environment,
        "conditions": conditions,
        "summary": summary,
        "records": records,
    }
    (out_dir / "results.json").write_text(json.dumps(doc, indent=2, ensure_ascii=False) + "\n")
    with (out_dir / "results.csv").open("w", newline="") as f:
        w = csv.DictWriter(f, fieldnames=CSV_COLUMNS + ["extra"], extrasaction="ignore")
        w.writeheader()
        for rec in records:
            row = {k: rec.get(k, "") for k in CSV_COLUMNS}
            extra = {
                k: v for k, v in rec.items() if k not in CSV_COLUMNS and k not in ("v", "_line")
            }
            row["extra"] = json.dumps(extra, ensure_ascii=False, sort_keys=True) if extra else ""
            w.writerow(row)
    return summary


def default_run_id() -> str:
    return time.strftime("%Y%m%dT%H%M%S")


def capture_serial(port: str, baud: int, duration_s: float, stop_on_end: str | None) -> str:
    """Reads a device console. Requires the optional `hw` extra (pyserial)."""
    try:
        import serial  # type: ignore[import-untyped]
    except ImportError as e:  # pragma: no cover - depends on the operator's setup
        raise SystemExit("pyserial is required: uv run --extra hw giii measure capture ...") from e
    lines: list[str] = []
    deadline = time.monotonic() + duration_s
    with serial.Serial(port, baud, timeout=0.5) as s:
        while time.monotonic() < deadline:
            raw = s.readline()
            if not raw:
                continue
            line = raw.decode("utf-8", errors="replace").rstrip("\r\n")
            print(line)
            lines.append(line)
            if (
                stop_on_end
                and line.startswith(PREFIX)
                and '"kind":"end"' in line
                and f'"suite":"{stop_on_end}"' in line
            ):
                break
    return "\n".join(lines) + "\n"
