import json
import shutil
from pathlib import Path

import pytest

REPO = Path(__file__).resolve().parents[2]


@pytest.fixture
def repo() -> Path:
    return REPO


@pytest.fixture
def mini_repo(tmp_path: Path) -> Path:
    """A minimal repository layout that passes `giii pins`; tests then break one thing."""
    shutil.copy(REPO / "toolchain.lock.json", tmp_path)
    shutil.copytree(REPO / "third_party", tmp_path / "third_party")
    lock = json.loads((tmp_path / "toolchain.lock.json").read_text())
    c = lock["container"]
    ref = f"{c['image']}:{c['tag']}@{c['digest']}"
    (tmp_path / ".devcontainer").mkdir()
    (tmp_path / ".devcontainer" / "Dockerfile").write_text(f"FROM {ref}\n")
    wf = tmp_path / ".github" / "workflows"
    wf.mkdir(parents=True)
    (wf / "ci.yml").write_text(
        "on:\n  pull_request:\npermissions:\n  contents: read\njobs:\n  a:\n"
        f"    container: {ref}\n    steps:\n"
        "      - uses: actions/checkout@3d3c42e5aac5ba805825da76410c181273ba90b1\n"
    )
    main = tmp_path / "firmware" / "main"
    main.mkdir(parents=True)
    idf = lock["esp_idf"]["version"].lstrip("v")
    (main / "idf_component.yml").write_text(f'dependencies:\n  idf: "{idf}"\n')
    (main / "main.c").write_text('#include "esp_log.h"\n')
    (tmp_path / "firmware" / "dependencies.lock").write_text(
        f"dependencies:\n  idf:\n    source:\n      type: idf\n    version: {idf}\n"
        "target: esp32s3\n"
    )
    (tmp_path / "tools").mkdir()
    (tmp_path / "tools" / "uv.lock").write_text("")
    return tmp_path
