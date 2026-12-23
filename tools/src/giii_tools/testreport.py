"""`giii tests report`: one table of what was tested where.

Merges JUnit XML from CI (ctest / pytest) with the hardware test registry
(tests/hardware/registry.json) and an optional directory of hardware runs, so a
report can never present simulator or host results as hardware results.
"""

from __future__ import annotations

import xml.etree.ElementTree as ET
from pathlib import Path
from typing import Any

from .common import load_json, repo_root

ENV_LABEL = {
    "host": "CI (host / fake backend)",
    "firmware-build": "CI (firmware build only)",
    "hardware": "実機",
}


def junit_cases(path: Path) -> list[dict[str, str]]:
    cases = []
    for tc in ET.parse(path).getroot().iter("testcase"):
        if tc.find("failure") is not None or tc.find("error") is not None:
            status = "fail"
        elif tc.find("skipped") is not None:
            status = "skipped"
        else:
            status = "pass"
        name = ".".join(filter(None, [tc.get("classname"), tc.get("name")]))
        cases.append({"name": name, "status": status})
    return cases


def hardware_status(runs_dir: Path | None) -> dict[str, dict[str, Any]]:
    found: dict[str, dict[str, Any]] = {}
    if runs_dir is None or not runs_dir.is_dir():
        return found
    for results in sorted(runs_dir.glob("*/results.json")):
        doc = load_json(results)
        if doc.get("environment") != "hardware":
            continue  # simulator / QEMU runs never satisfy a hardware test
        for test_id in doc.get("conditions", {}).get("covers", []):
            found[test_id] = {"verdict": doc["summary"]["verdict"], "run": doc["run_id"]}
    return found


def build(
    junit: list[tuple[str, Path]], runs_dir: Path | None, root: Path | None = None
) -> tuple[str, bool]:
    root = root or repo_root()
    rows: list[str] = ["| 環境 | 試験 | 結果 |", "|---|---|---|"]
    ok = True
    for env, path in junit:
        for c in junit_cases(path):
            ok &= c["status"] != "fail"
            rows.append(f"| {ENV_LABEL.get(env, env)} | {c['name']} | {c['status']} |")
    registry = load_json(root / "tests" / "hardware" / "registry.json")
    hw = hardware_status(runs_dir)
    not_run = 0
    for t in registry["tests"]:
        st = hw.get(t["id"])
        if st:
            result = f"{st['verdict']} (run {st['run']})"
            ok &= st["verdict"] != "fail"
        else:
            result = "未実行（実機が必要）"
            not_run += 1
        rows.append(f"| {ENV_LABEL['hardware']} | {t['id']}: {t['title']} | {result} |")
    header = [
        "## GiiiCon test report",
        "",
        "CI の成功は host / fake backend とビルドのみを意味する。実機の行は記録された実機 run が"
        "ある場合だけ結果を表示する。",
        "",
        f"実機試験: {len(registry['tests']) - not_run} 件実施 / {not_run} 件未実行",
        "",
    ]
    return "\n".join(header + rows) + "\n", ok
