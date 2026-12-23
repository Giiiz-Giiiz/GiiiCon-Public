"""Standalone projects use deployed artifacts, without editing OS sources."""

import json
import shutil
import os
from pathlib import Path

import pytest

from giii_tools import devtool, package
from giii_tools.cli import build_parser


@pytest.mark.parametrize("kind", devtool.TEMPLATES)
def test_templates(tmp_path, kind):
    project = tmp_path / "my-app"
    assert devtool.new(project, kind).ok
    assert devtool.lint(project).ok
    assert not devtool.new(project, kind).ok
    if kind not in ("wasm-c", "wasm-rust", "native"):
        assert devtool.build(project).ok
        artifact = package.parse((project / "dist/my-app.giii").read_bytes())
        assert artifact.manifest["id"] == "dev.example.my-app"
        assert not any(p.startswith("dist/") for p in artifact.entries)
        assert "giii-project.json" not in artifact.entries


def test_wasm_actual_compile(tmp_path):
    cc = (
        os.environ.get("GIII_WASM_CC")
        or shutil.which("clang")
        or shutil.which("clang-18")
    )
    if Path("/opt/homebrew/opt/llvm/bin/clang").exists():
        cc = "/opt/homebrew/opt/llvm/bin/clang"
    assert cc, "WASM compiler required for SDK acceptance test"
    project = tmp_path / "c-app"
    assert devtool.new(project, "wasm-c").ok
    result = devtool.build(project, compiler=cc)
    assert result.ok, result.errors
    artifact = package.parse((project / "dist/c-app.giii").read_bytes())
    assert artifact.entries["app.wasm"].startswith(b"\x00asm")
    assert "main.c" not in artifact.entries


def test_sign_preserves_payload(tmp_path):
    project = tmp_path / "my-app"
    assert devtool.new(project, "lua").ok
    assert devtool.build(project).ok
    original = project / "dist/my-app.giii"
    key = tmp_path / "key.pem"
    package.keygen(key)
    out = tmp_path / "signed.giii"
    assert devtool.sign(original, out, key).ok
    assert (
        package.parse(out.read_bytes()).entries
        == package.parse(original.read_bytes()).entries
    )
    assert package.parse(out.read_bytes()).key


def test_missing_source_and_invalid_id(tmp_path):
    project = tmp_path / "missing"
    assert not devtool.new(project, "lua", "bad").ok
    assert not project.exists()
    assert devtool.new(project, "lua").ok
    (project / "main.lua").unlink()
    assert not devtool.build(project).ok


def test_no_stale_build_assets(tmp_path):
    project = tmp_path / "my-app"
    assert devtool.new(project, "lua").ok
    (project / "helper.lua").write_text("return 1")
    assert devtool.build(project).ok
    (project / "helper.lua").unlink()
    assert devtool.build(project).ok
    assert (
        "helper.lua"
        not in package.parse((project / "dist/my-app.giii").read_bytes()).entries
    )


def _bmp(width, height, bpp=24):
    stride = (width * bpp // 8 + 3) & ~3
    pixels = bytes(stride * height)
    header = (
        b"BM"
        + (54 + len(pixels)).to_bytes(4, "little")
        + bytes(4)
        + (54).to_bytes(4, "little")
    )
    info = (
        (40).to_bytes(4, "little")
        + width.to_bytes(4, "little", signed=True)
        + height.to_bytes(4, "little", signed=True)
        + (1).to_bytes(2, "little")
        + bpp.to_bytes(2, "little")
        + bytes(24)
    )
    return header + info + pixels


def test_icon_is_checked_and_packaged(tmp_path):
    project = tmp_path / "my-app"
    assert devtool.new(project, "lua").ok
    manifest = json.loads((project / "manifest.json").read_text())
    manifest["icon"] = "icon.bmp"
    (project / "manifest.json").write_text(json.dumps(manifest))
    assert not devtool.lint(project).ok  # missing
    (project / "icon.bmp").write_bytes(_bmp(97, 96))
    assert any("over 96x96" in e for e in devtool.lint(project).errors)
    (project / "icon.bmp").write_bytes(_bmp(96, 96, bpp=8))
    assert any("unsupported" in e for e in devtool.lint(project).errors)
    (project / "icon.bmp").write_bytes(_bmp(96, 96))
    assert devtool.build(project).ok
    entries = package.parse((project / "dist/my-app.giii").read_bytes()).entries
    assert entries["icon.bmp"] == (project / "icon.bmp").read_bytes()
    manifest["icon"] = "../icon.bmp"
    (project / "manifest.json").write_text(json.dumps(manifest))
    assert not devtool.lint(project).ok


def test_description_fits_the_device(tmp_path):
    project = tmp_path / "my-app"
    assert devtool.new(project, "lua").ok
    manifest = json.loads((project / "manifest.json").read_text())
    manifest["description"] = {
        "en": "Tilt to fly.",
        "ja": "傾けて飛ぶ。" * 13,
    }  # 78 chars
    (project / "manifest.json").write_text(json.dumps(manifest))
    assert devtool.lint(project).ok
    manifest["description"]["ja"] = "傾けて飛ぶ。" * 14  # 84 chars
    (project / "manifest.json").write_text(json.dumps(manifest))
    assert not devtool.lint(project).ok
    manifest["description"] = {"ja": "説明"}  # en is required
    (project / "manifest.json").write_text(json.dumps(manifest))
    assert not devtool.lint(project).ok


@pytest.mark.parametrize(
    "command,args",
    [("run", ["dev.example.app"]), ("install", ["app.giii"]), ("logs", [])],
)
def test_usb_shortcuts(command, args):
    parsed = build_parser().parse_args([command, *args, "--port", "/dev/ttyACM0"])
    assert parsed.action == command
    assert parsed.args == args


def test_rust_dependency_is_sdk_location(tmp_path):
    project = tmp_path / "rust-app"
    assert devtool.new(project, "wasm-rust").ok
    assert "@SDK_RUST@" not in (project / "Cargo.toml").read_text()
    assert (
        json.loads((project / "giii-project.json").read_text())["template"]
        == "wasm-rust"
    )


def test_lint_refuses_internal_dependency(tmp_path):
    project = tmp_path / "my-app"
    assert devtool.new(project, "wasm-c").ok
    (project / "main.c").write_text('#include "components/giii_hal/private.h"\n')
    assert not devtool.lint(project).ok


@pytest.mark.parametrize("kind", ["lua", "wasm-c"])
def test_new_build_sim_artifact(tmp_path, kind):
    from giii_tools.cli import main

    project = tmp_path / "sim-app"
    assert main(["new", str(project), "--template", kind]) == 0
    command = ["build", str(project)]
    if (
        kind == "wasm-c"
        and not os.environ.get("GIII_WASM_CC")
        and Path("/opt/homebrew/opt/llvm/bin/clang").exists()
    ):
        command += ["--compiler", "/opt/homebrew/opt/llvm/bin/clang"]
    assert main(command) == 0
    artifact = project / "dist/sim-app.giii"
    screenshot = tmp_path / "screen.ppm"
    assert (
        main(
            [
                "sim",
                str(artifact),
                "--frames",
                "2",
                "--screen",
                str(screenshot),
                "--storage",
                str(tmp_path / "storage"),
            ]
        )
        == 0
    )
    assert screenshot.read_bytes().startswith(b"P6")
