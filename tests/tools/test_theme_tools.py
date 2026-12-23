"""Themes (#23): the editor schema, `giii theme lint`, and reproducible sample assets."""

import importlib.util
import json
from pathlib import Path

import pytest

from giii_tools import theme
from giii_tools.schema import validator

ROOT = Path(__file__).resolve().parents[2]
THEMES = ROOT / "examples" / "themes"
SAMPLES = ["retro", "minimal", "large"]


@pytest.mark.parametrize("name", SAMPLES)
def test_samples_match_the_schema(name):
    v = validator(ROOT, theme.SCHEMA)
    data = json.loads((THEMES / name / "theme.json").read_text())
    assert list(v.iter_errors(data)) == []


@pytest.mark.parametrize(
    "bad",
    [
        {"schema": 1, "script": "os.exit()"},
        {"schema": 1, "colors": {"text": "white"}},
        {"schema": 1, "animation": {"ms": 5000}},
        {"schema": 1, "wallpaper": "../../secret.bmp"},
        {"schema": 1, "wallpaper": "/abs.bmp"},
        {"schema": 1, "layout": {"home": "carousel"}},
        {"schema": 2},
        {"colors": {}},
    ],
)
def test_schema_refuses(bad):
    v = validator(ROOT, theme.SCHEMA)
    assert list(v.iter_errors(bad)) != []


def test_lint_refuses_code_in_a_theme(tmp_path):
    (tmp_path / "theme.json").write_text('{"schema": 1}')
    (tmp_path / "manifest.json").write_text(
        json.dumps({"type": "theme", "runtime": "lua", "entry": "main.lua"})
    )
    r = theme.lint(tmp_path, ROOT)
    assert any("no runtime or entry" in e for e in r.errors)


def test_lint_reports_unreadable_colours(tmp_path):
    (tmp_path / "theme.json").write_text(
        '{"schema": 1, "colors": {"background": "#ffffff", "text": "#fafafa"}}'
    )
    r = theme.lint(tmp_path, ROOT)
    if theme._checker(ROOT) is None:
        pytest.skip("build/host/giii_theme_check not built")
    assert any("contrast" in e for e in r.errors)


def test_sample_assets_are_reproducible(tmp_path):
    spec = importlib.util.spec_from_file_location("gen", THEMES / "generate.py")
    gen = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(gen)
    gen.HERE = tmp_path
    gen.retro()
    gen.large()
    for f in tmp_path.rglob("*"):
        if f.is_file():
            rel = f.relative_to(tmp_path)
            assert f.read_bytes() == (THEMES / rel).read_bytes(), rel


def test_font_provenance_matches():
    import hashlib

    meta = json.loads((THEMES / "FONTS.json").read_text())
    for rel, sha in meta["outputs"].items():
        assert hashlib.sha256((THEMES / rel).read_bytes()).hexdigest() == sha
