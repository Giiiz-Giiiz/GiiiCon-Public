import re
import shutil
from pathlib import Path

import pytest

from giii_tools import abi

HEADER = """
#ifndef X_H
#define X_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#define GIII_SDK_VERSION_MAJOR 0
#define GIII_SDK_VERSION_MINOR 1
#define GIII_SDK_VERSION_PATCH 0
/* a comment; with a semicolon */
typedef struct { int a; } giii_thing_t;
typedef void (*giii_cb_t)(int value);
int giii_do(giii_thing_t *t);
#ifdef __cplusplus
}
#endif
#endif
"""


def test_parse_header_classifies_declarations() -> None:
    symbols, errors = abi.parse_header(HEADER)
    assert errors == []
    assert symbols["giii_thing_t"]["kind"] == "typedef"
    assert symbols["giii_cb_t"]["kind"] == "typedef"
    assert symbols["giii_do"]["kind"] == "function"
    assert "extern" not in str(symbols)


def test_unknown_construct_is_an_error() -> None:
    _, errors = abi.parse_header("int giii_global;\n")
    assert errors


@pytest.mark.parametrize(
    ("base", "cur", "breaking", "ok"),
    [
        ("0.1.0", "0.1.0", False, False),  # change without bump
        ("0.1.0", "0.1.1", False, True),  # addition, patch bump
        ("0.1.0", "0.1.1", True, False),  # breaking needs minor while 0.x
        ("0.1.0", "0.2.0", True, True),
        ("1.2.0", "1.3.0", True, False),  # breaking needs major after 1.0
        ("1.2.0", "2.0.0", True, True),
    ],
)
def test_version_bump_rules(base: str, cur: str, breaking: bool, ok: bool) -> None:
    assert (abi.required_bump_ok(base, cur, breaking, True) is None) == ok


@pytest.fixture
def sdk_copy(tmp_path: Path, repo: Path) -> Path:
    shutil.copytree(repo / "sdk", tmp_path / "sdk")
    return tmp_path


def test_repository_matches_baseline(repo: Path) -> None:
    assert abi.check(repo).errors == []


def test_signature_change_is_breaking(sdk_copy: Path) -> None:
    h = sdk_copy / "sdk/include/giii/sdk.h"
    h.write_text(
        h.read_text().replace(
            "int64_t giii_time_monotonic_us(void);",
            "uint64_t giii_time_monotonic_us(void);",
        )
    )
    errs = abi.check(sdk_copy).errors
    assert any("BREAKING: giii_time_monotonic_us" in e for e in errs)
    assert abi.update(sdk_copy).errors  # refused without a version bump


def test_breaking_change_with_minor_bump_updates_baseline(sdk_copy: Path) -> None:
    h = sdk_copy / "sdk/include/giii/sdk.h"
    text = h.read_text().replace(
        "int64_t giii_time_monotonic_us(void);",
        "uint64_t giii_time_monotonic_us(void);",
    )
    minor = int(re.search(r"#define GIII_SDK_VERSION_MINOR (\d+)", text).group(1))
    text = text.replace(
        f"#define GIII_SDK_VERSION_MINOR {minor}",
        f"#define GIII_SDK_VERSION_MINOR {minor + 1}",
    )
    h.write_text(text)
    assert abi.update(sdk_copy).errors == []
    assert abi.check(sdk_copy).errors == []


def test_baseline_rewrite_does_not_hide_breaking_change(
    repo: Path, monkeypatch
) -> None:
    import json

    previous, errors = abi.current_api(repo)
    assert not errors
    previous["symbols"]["giii_time_monotonic_us"]["decl"] = (
        "uint64_t giii_time_monotonic_us(void);"
    )
    monkeypatch.setattr(abi, "git", lambda *_args: json.dumps(previous))
    report = abi.check(repo, base_ref="pr-base")
    assert any("base-ref compatibility" in error for error in report.errors)
