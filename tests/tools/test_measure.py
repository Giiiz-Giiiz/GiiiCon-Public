import json
from pathlib import Path

from giii_tools import measure

GOOD = """\
I (310) giiicon: GiiiCon build abc-hardware-test
GIIIMEAS {"v":1,"suite":"boot","seq":0,"t_us":1,"kind":"meta","build_id":"abc","git_sha":"x","git_dirty":false,"profile":"hardware-test","board":"b","idf":"v5.5.4","toolchain_lock":"y"}
GIIIMEAS {"v":1,"suite":"boot","seq":1,"t_us":2,"kind":"value","name":"flash.size","value":16777216,"unit":"B"}
noise in between
GIIIMEAS {"v":1,"suite":"boot","seq":2,"t_us":3,"kind":"result","name":"psram.present","pass":true,"detail":""}
GIIIMEAS {"v":1,"suite":"boot","seq":3,"t_us":4,"kind":"end","records":4,"failed":0}
"""


def test_good_run_passes(tmp_path: Path) -> None:
    summary = measure.write_run(GOOD, tmp_path / "run1", {"covers": ["hw.boot.suite"]})
    assert summary["verdict"] == "pass"
    assert summary["build"]["build_id"] == "abc"
    assert (tmp_path / "run1/raw.log").read_text() == GOOD
    doc = json.loads((tmp_path / "run1/results.json").read_text())
    assert doc["environment"] == "hardware"
    assert len(doc["records"]) == 4
    csv_text = (tmp_path / "run1/results.csv").read_text()
    assert "flash.size" in csv_text and "16777216" in csv_text


def test_failed_result_fails_run(tmp_path: Path) -> None:
    raw = GOOD.replace('"pass":true', '"pass":false')
    assert measure.write_run(raw, tmp_path / "r", {})["verdict"] == "fail"


def test_missing_end_is_incomplete(tmp_path: Path) -> None:
    raw = "\n".join(ln for ln in GOOD.splitlines() if '"kind":"end"' not in ln)
    summary = measure.write_run(raw, tmp_path / "r", {})
    assert summary["suites"] == {"boot": False}
    assert summary["verdict"] == "fail"


def test_corrupt_line_is_reported(tmp_path: Path) -> None:
    raw = GOOD + 'GIIIMEAS {"v":1,"suite":"boot", broken\n'
    summary = measure.write_run(raw, tmp_path / "r", {})
    assert summary["parse_problems"]
    assert summary["verdict"] == "fail"


def test_prefix_after_log_decoration_is_found() -> None:
    records, problems = measure.parse_lines(
        ['[12:00:00] GIIIMEAS {"v":1,"suite":"s","seq":0,"t_us":0,"kind":"end"}']
    )
    assert problems == [] and records[0]["kind"] == "end"
