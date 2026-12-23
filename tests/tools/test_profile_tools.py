"""Settings profiles (#24): the PC lint agrees with the device registry; samples are clean."""

import json
import subprocess
from pathlib import Path

import pytest

from giii_tools import profile

ROOT = Path(__file__).resolve().parents[2]
SAMPLES = ["night", "pet", "left-handed", "accessibility"]


def test_registry_is_current():
    exe = ROOT / "build" / "host" / "giii_settings_dump"
    if not exe.is_file():
        pytest.skip("build/host/giii_settings_dump not built")
    out = subprocess.run([str(exe)], capture_output=True, text=True, check=True).stdout
    assert out == (ROOT / profile.REGISTRY).read_text(), (
        "regenerate: build/host/giii_settings_dump > sdk/settings/os-settings.json"
    )


@pytest.mark.parametrize("name", SAMPLES)
def test_samples_lint_clean(name):
    r = profile.lint(ROOT / "examples" / "profiles" / name, ROOT)
    assert r.ok and not r.warnings, (r.errors, r.warnings)


@pytest.mark.parametrize("name", ["secret-profile.json", "protected-profile.json"])
def test_negative_fixtures_fail(name):
    assert not profile.lint(ROOT / "tests" / "fixtures" / "settings" / name, ROOT).ok


@pytest.mark.parametrize(
    "settings,ok",
    [
        ({"display.brightness": 500}, False),
        ({"display.brightness": "50"}, False),
        ({"shell.language": "fr"}, False),
        ({"home.favorites": ["Bad Id"]}, False),
        ({"home.favorites": {"add": ["dev.a.b"]}}, True),
        ({"home.favorites": {"merge": ["dev.a.b"]}}, False),
        ({"account.token": "x"}, False),
        ({"future.setting": 1}, True),  # devices skip it (a warning)
    ],
)
def test_values(settings, ok):
    assert profile.lint_data({"schema": 1, "settings": settings}, ROOT).ok == ok


def test_export_golden_lints_clean():
    data = json.loads((ROOT / "tests/fixtures/settings/export-golden.json").read_text())
    r = profile.lint_data(data, ROOT)
    assert r.ok and not r.warnings
