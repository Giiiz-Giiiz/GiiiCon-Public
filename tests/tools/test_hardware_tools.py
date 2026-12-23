"""Hardware profiles (#26): the PC lint agrees with the device's checks; samples are clean."""

import json
from pathlib import Path

import jsonschema
import pytest

from giii_tools import hardware

ROOT = Path(__file__).resolve().parents[2]
SAMPLES = ["ports-input", "light-sensor"]
NEGATIVE = ["five-volt-logic", "missing-port", "over-budget", "home-button"]


def _built() -> bool:
    return (ROOT / "build/host/giii_hw_check").is_file()


@pytest.mark.parametrize("name", SAMPLES)
def test_samples_lint_clean(name):
    r = hardware.lint(
        ROOT / "examples/hardware" / name, ROOT, drivers=["dev.giiicon.drivers.bh1750"]
    )
    assert r.ok, r.errors
    if _built():
        assert not r.warnings, r.warnings


@pytest.mark.parametrize("name", NEGATIVE)
def test_negative_fixtures_are_refused(name):
    r = hardware.lint(ROOT / "tests/fixtures/hardware" / f"{name}.json", ROOT)
    assert not r.ok


def test_the_hardware_test_build_keeps_its_marker_pin():
    if not _built():
        pytest.skip("build/host/giii_hw_check not built")
    r = hardware.lint(ROOT / "examples/hardware/ports-input", ROOT, hardware_test=True)
    assert not r.ok and any("measurement marker" in e for e in r.errors)


def test_drivers_are_checked_when_named():
    if not _built():
        pytest.skip("build/host/giii_hw_check not built")
    r = hardware.lint(
        ROOT / "examples/hardware/light-sensor", ROOT, drivers=["dev.other"]
    )
    assert not r.ok and any("not installed" in e for e in r.errors)


def test_schema_refuses_what_the_device_refuses():
    schema = json.loads((ROOT / "sdk/schema/hardware.schema.json").read_text())
    for bad in [
        {"schema": 1, "ports": {"D": {"use": "gpio"}}},
        {"schema": 1, "ports": {"A": {"use": "i2c", "script": "x"}}},
        {
            "schema": 1,
            "ports": {"B": {"use": "gpio", "inputs": [{"button": "HOME", "pin": 1}]}},
        },
        {"schema": 1, "ports": {"A": {"use": "i2c", "devices": [{"address": 0}]}}},
        {
            "schema": 1,
            "ports": {
                "A": {"use": "i2c", "devices": [{"address": 35, "logic_mv": 5000}]}
            },
        },
    ]:
        with pytest.raises(jsonschema.ValidationError):
            jsonschema.validate(bad, schema)


@pytest.mark.parametrize("name", SAMPLES)
def test_samples_pack(name, tmp_path):
    from giii_tools import package

    out = tmp_path / "x.giii"
    assert package.pack_dir(ROOT / "examples/hardware" / name, out, None).ok
    assert package.verify_file(out).ok
