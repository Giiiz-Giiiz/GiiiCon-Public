import json
from pathlib import Path

import pytest

from giii_tools import abi, compatibility, package


def test_old_sdk_golden_package_remains_compatible(repo: Path) -> None:
    archive = repo / "tests/fixtures/packages/hello-signed.giii"
    parsed = package.parse(archive.read_bytes())
    assert compatibility.check_manifest(parsed.manifest, repo).ok


@pytest.mark.parametrize(
    ("sdk", "reason"),
    [
        ({"min": "9.0.0"}, "needs SDK"),
        ({"min": "0.1.0", "exact": "0.1.0"}, "exact Experimental SDK"),
        ({"min": "0.1.0", "features": ["storage@2"]}, "storage@1"),
        ({"min": "0.1.0", "features": ["unknown@1"]}, "unavailable"),
        ({"min": "0.1.0", "features": ["mic@0"]}, "invalid"),
        ({"min": "0.1.0", "features": ["mic@1", "mic@2"]}, "duplicate"),
    ],
)
def test_incompatible_sdk_reason(repo: Path, sdk: dict, reason: str) -> None:
    report = compatibility.check_manifest({"sdk": sdk}, repo)
    assert not report.ok
    assert any(reason in error for error in report.errors)


def test_exact_current_sdk_and_feature_revision(repo: Path) -> None:
    version = abi.current_api(repo)[0]["sdk_version"]
    assert compatibility.check_manifest(
        {"sdk": {"min": "0.1.0", "exact": version, "features": ["storage@1"]}}, repo
    ).ok


def test_feature_registry_tracks_generated_c_declarations(repo: Path) -> None:
    features = json.loads((repo / "sdk/abi/features.json").read_text())["features"]
    generated = (repo / "sdk/abi/feature_revisions.inc").read_text()
    for name, info in features.items():
        assert (
            f'GIII_FEATURE_REVISION("{name}", "{info["maturity"]}", {info["revision"]})'
            in generated
        )


def test_wasm_binding_signature_drift_is_rejected(tmp_path: Path, repo: Path) -> None:
    # This independent copy has only SDK files: add runtime source for parity.
    from giii_tools.common import repo_root
    import shutil

    root = repo_root()
    sdk_copy = tmp_path
    shutil.copytree(repo / "sdk", sdk_copy / "sdk")
    target = sdk_copy / "components/giii_wasm/src"
    target.mkdir(parents=True)
    shutil.copy(root / "components/giii_wasm/src/runtime.c", target / "runtime.c")
    header = sdk_copy / "sdk/wasm/include/giii_wasm.h"
    header.write_text(
        header.read_text().replace(
            "int64_t giii_time_us(void)", "int32_t giii_time_us(void)"
        )
    )
    assert any("WASM C binding time_us" in error for error in abi.wasm_api(sdk_copy)[1])


def test_usb_install_refuses_before_transfer(repo: Path, capsys) -> None:
    from argparse import Namespace

    from giii_tools import usbcli

    class Device:
        def info(self):
            return {"sdk": 0x000201, "sdk_feature_revisions": {"mic": 1}}

        def install(self, *_args, **_kwargs):
            pytest.fail("incompatible archive must not be transferred")

    args = Namespace(
        action="install",
        args=[str(repo / "tests/fixtures/packages/hello-feature-mismatch.giii")],
        replace=False,
    )
    assert usbcli._do(Device(), args) == 1
    assert "needs mic@2" in capsys.readouterr().out


def test_old_sdk_signed_wasm_artifact_runs_unchanged(
    repo: Path, tmp_path: Path
) -> None:
    from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey

    from giii_tools.cli import main

    # This compiled fixture predates the additive 0.2.1 imports. Preserve its
    # bytes in a signed old-SDK package; do not rebuild it with today's SDK.
    module = (repo / "tests/fixtures/wasm/beeper.wasm").read_bytes()
    manifest = {
        "manifest_version": 1,
        "id": "dev.giii.old-wasm",
        "type": "app",
        "name": {"en": "Old SDK"},
        "version": "1.0.0",
        "publisher": "test-publisher",
        "sdk": {"min": "0.2.0"},
        "runtime": "wasm",
        "entry": "app.wasm",
        "license": "MIT",
    }
    archive = tmp_path / "old-sdk.giii"
    archive.write_bytes(
        package.build(
            manifest,
            [package.Entry("app.wasm", module)],
            Ed25519PrivateKey.from_private_bytes(bytes(range(32))),
        )
    )
    assert package.parse(archive.read_bytes()).entries["app.wasm"] == module
    assert compatibility.check_manifest(manifest, repo).ok
    assert main(["sim", str(archive), "--frames", "2", "--storage", str(tmp_path)]) == 0
