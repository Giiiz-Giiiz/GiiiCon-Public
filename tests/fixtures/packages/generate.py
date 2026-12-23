"""Regenerates the golden packages: `uv run --project tools python tests/fixtures/packages/generate.py`.

The keys below are TEST-ONLY (fixed seeds, public in the repository). Never
use them to sign anything that is distributed.
"""

from __future__ import annotations

from pathlib import Path

import json

from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey
from giii_tools.package import Entry, build, parse

HERE = Path(__file__).parent
KEY_A = Ed25519PrivateKey.from_private_bytes(bytes(range(32)))
KEY_B = Ed25519PrivateKey.from_private_bytes(bytes(range(32, 64)))


def app(version: str, **extra) -> dict:
    m = {
        "manifest_version": 1,
        "id": "dev.giiicon.tests.hello",
        "type": "app",
        "name": {"en": "Hello", "ja": "ハロー"},
        "version": version,
        "publisher": "giiicon-tests",
        "sdk": {"min": "0.2.0"},
        "runtime": "native-builtin",
        "entry": "giii_app_main",
        "permissions": ["bluetooth"],
        "resources": {"memory_min": 4096, "memory_request": 65536},
        "required_features": ["display"],
        "license": "MIT",
    }
    m.update(extra)
    return m


THEME = {
    "manifest_version": 1,
    "id": "dev.giiicon.tests.retro",
    "type": "theme",
    "name": {"en": "Retro"},
    "version": "1.0.0",
    "publisher": "giiicon-tests",
    "sdk": {"min": "0.2.0"},
    "license": "CC0-1.0",
}

PROFILE = {
    "manifest_version": 1,
    "id": "dev.giiicon.tests.night",
    "type": "profile",
    "name": {"en": "Night"},
    "version": "1.0.0",
    "publisher": "giiicon-tests",
    "sdk": {"min": "0.2.0"},
    "dependencies": [
        {"id": "dev.giiicon.tests.retro", "min": "1.0.0", "below": "2.0.0"}
    ],
    "license": "CC0-1.0",
}

FILES = [
    Entry("bin/app.bin", b"\x7fAPP" + bytes(range(200))),
    Entry("assets/icon.txt", b"*\n"),
]


def main() -> None:
    out = {
        "hello-sdk-pinned.giii": build(
            app("0.1.0", sdk={"min": "0.2.0", "exact": "0.2.0", "features": ["mic@1"]}),
            FILES,
            KEY_A,
        ),
        "hello-feature-mismatch.giii": build(
            app("0.1.0", sdk={"min": "0.2.0", "features": ["mic@2"]}), FILES, KEY_A
        ),
        "hello-unsigned.giii": build(app("0.1.0"), FILES),
        "hello-signed.giii": build(app("0.1.0"), FILES, KEY_A),
        "hello-v2-signed.giii": build(
            app("0.2.0"), [*FILES, Entry("assets/new.txt", b"v2")], KEY_A
        ),
        "hello-otherkey.giii": build(app("0.3.0"), FILES, KEY_B),
        "hello-needs-sdk9.giii": build(
            app("0.1.1", sdk={"min": "9.0.0"}), FILES, KEY_A
        ),
        "hello-needs-gps.giii": build(
            app("0.1.2", required_features=["gps"]), FILES, KEY_A
        ),
        # USB sideload (#20): native code needs its own consent.
        "native-signed.giii": build(
            app(
                "0.1.0",
                id="dev.giiicon.tests.native",
                runtime="native-elf",
                entry="app.elf",
            ),
            [Entry("app.elf", b"\x7fELF" + bytes(64))],
            KEY_A,
        ),
        "theme-signed.giii": build(
            THEME, [Entry("theme.json", b'{"accent":"#ff8800"}')], KEY_A
        ),
        "profile-needs-theme.giii": build(
            PROFILE, [Entry("settings.json", b"{}")], KEY_A
        ),
    }
    golden = {}
    for name, blob in out.items():
        (HERE / name).write_bytes(blob)
        p = parse(blob)
        golden[name] = {
            "sha256": p.sha256,
            "key": p.key or "",
            "id": p.manifest["id"],
            "version": p.manifest["version"],
            "entries": len(p.entries),
        }
        print(name, len(blob))
    # The C tests compare their own results with these (packer == device verifier).
    (HERE / "golden.json").write_text(
        json.dumps(golden, indent=2, sort_keys=True) + "\n"
    )


if __name__ == "__main__":
    main()
