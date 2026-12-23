"""Extension points (#25): samples and templates follow the published schema and pack."""

import json
from pathlib import Path

import jsonschema
import pytest

from giii_tools import package

ROOT = Path(__file__).resolve().parents[2]
SCHEMA = json.loads((ROOT / "sdk/schema/contributes.schema.json").read_text())
DIRS = sorted(
    [p for p in (ROOT / "examples/extensions").iterdir() if p.is_dir()]
    + [p for p in (ROOT / "sdk/templates/extensions").iterdir() if p.is_dir()]
)


@pytest.mark.parametrize("d", DIRS, ids=lambda p: f"{p.parent.name}/{p.name}")
def test_contributes_follow_the_schema(d):
    jsonschema.validate(json.loads((d / "contributes.json").read_text()), SCHEMA)
    for c in json.loads((d / "contributes.json").read_text())["contributes"]:
        entry = c.get("entry") or json.loads((d / "manifest.json").read_text())["entry"]
        assert (d / entry).is_file(), entry


@pytest.mark.parametrize("d", DIRS, ids=lambda p: f"{p.parent.name}/{p.name}")
def test_packs(d, tmp_path):
    out = tmp_path / "x.giii"
    assert package.pack_dir(d, out, None).ok
    assert package.verify_file(out).ok


@pytest.mark.parametrize(
    "c",
    [
        {"point": "home.widget", "id": "w", "size": "3x3"},
        {"point": "home.widget", "id": "w", "fps": 30},
        {"point": "share.target", "id": "s"},
        {"point": "background.job", "id": "j", "every_s": 5},
        {"point": "home.widget", "id": "w", "entry": "../x.lua"},
        {"point": "home.widget", "id": "w", "script": "x"},
        {"point": "system.root", "id": "x"},
    ],
)
def test_refused(c):
    with pytest.raises(jsonschema.ValidationError):
        jsonschema.validate({"schema": 1, "contributes": [c]}, SCHEMA)
