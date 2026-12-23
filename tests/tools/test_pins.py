import json
from pathlib import Path

from giii_tools import pins


def errors(root: Path) -> list[str]:
    return pins.run(root=root).errors


def test_repository_is_pinned(repo: Path) -> None:
    assert errors(repo) == []


def test_minimal_layout_passes(mini_repo: Path) -> None:
    assert errors(mini_repo) == []


def test_unpinned_action_is_rejected(mini_repo: Path) -> None:
    wf = mini_repo / ".github/workflows/ci.yml"
    wf.write_text(wf.read_text() + "      - uses: actions/cache@v4\n")
    assert any("actions/cache@v4" in e for e in errors(mini_repo))


def test_range_version_is_rejected(mini_repo: Path) -> None:
    manifest = mini_repo / "firmware/main/idf_component.yml"
    manifest.write_text(manifest.read_text() + '  lvgl/lvgl: "^9.2.0"\n')
    assert any("not an exact pin" in e for e in errors(mini_repo))


def test_exact_but_unrecorded_component_is_rejected(mini_repo: Path) -> None:
    manifest = mini_repo / "firmware/main/idf_component.yml"
    manifest.write_text(manifest.read_text() + '  lvgl/lvgl: "9.2.0"\n')
    assert any("not recorded" in e for e in errors(mini_repo))


def test_recorded_component_passes(mini_repo: Path) -> None:
    lock_path = mini_repo / "toolchain.lock.json"
    lock = json.loads(lock_path.read_text())
    lock["components"]["managed"]["lvgl/lvgl"] = {"version": "9.2.0", "license": "MIT"}
    lock_path.write_text(json.dumps(lock))
    manifest = mini_repo / "firmware/main/idf_component.yml"
    manifest.write_text(manifest.read_text() + '  lvgl/lvgl: "9.2.0"\n')
    dl = mini_repo / "firmware/dependencies.lock"
    dl.write_text(
        dl.read_text().replace("target:", "  lvgl/lvgl:\n    version: 9.2.0\ntarget:")
    )
    assert errors(mini_repo) == []


def test_container_digest_drift_is_rejected(mini_repo: Path) -> None:
    (mini_repo / ".devcontainer/Dockerfile").write_text("FROM espressif/idf:latest\n")
    assert any("Dockerfile" in e for e in errors(mini_repo))


def test_lock_requires_commit_sha(mini_repo: Path) -> None:
    lock_path = mini_repo / "toolchain.lock.json"
    lock = json.loads(lock_path.read_text())
    lock["esp_idf"]["commit"] = "v5.5.4"
    lock_path.write_text(json.dumps(lock))
    assert any("40-character" in e for e in errors(mini_repo))


def test_arduino_is_forbidden(mini_repo: Path) -> None:
    (mini_repo / "firmware/main/main.c").write_text("#include <Arduino.h>\n")
    assert any("forbidden" in e for e in errors(mini_repo))


def test_pr_workflow_cannot_use_secrets(mini_repo: Path) -> None:
    wf = mini_repo / ".github/workflows/ci.yml"
    wf.write_text(
        wf.read_text() + "        env:\n          KEY: ${{ secrets.SIGNING_KEY }}\n"
    )
    assert any("secrets.SIGNING_KEY" in e for e in errors(mini_repo))


def test_pr_workflow_needs_read_only_permissions(mini_repo: Path) -> None:
    wf = mini_repo / ".github/workflows/ci.yml"
    wf.write_text(wf.read_text().replace("contents: read", "contents: write"))
    assert any("read-only" in e for e in errors(mini_repo))


def test_pull_request_target_is_rejected(mini_repo: Path) -> None:
    wf = mini_repo / ".github/workflows/ci.yml"
    wf.write_text(wf.read_text().replace("pull_request:", "pull_request_target:"))
    assert any("pull_request_target" in e for e in errors(mini_repo))


def test_modified_vendored_file_is_rejected(mini_repo: Path) -> None:
    f = mini_repo / "third_party/monocypher/src/monocypher.c"
    f.write_text(f.read_text() + "/* local patch */\n")
    assert any("was modified" in e for e in errors(mini_repo))


def test_unrecorded_vendored_dir_is_rejected(mini_repo: Path) -> None:
    extra = mini_repo / "third_party/other"
    extra.mkdir()
    (extra / "VENDOR.json").write_text('{"commit": "x", "files": {}}')
    assert any("not recorded" in e for e in errors(mini_repo))
