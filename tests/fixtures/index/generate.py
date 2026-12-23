"""Regenerates the library samples and the index test sites:
`uv run --project tools python tests/fixtures/index/generate.py`.

TEST-ONLY keys (fixed seeds, public in the repository). The official index is
signed with keys kept offline by the maintainers (ADR-006 / ADR-009); never use
these for anything a device should trust outside development.

Outputs
- library/artifacts/*.giii, library/packages/<id>/package.json: one app, one
  theme and one profile, as a pull request would add them
- tests/fixtures/index/site1: index built from the library at NOW
- tests/fixtures/index/site2: site1 + hello 0.2.0 + a revoked version, one day later
- tests/fixtures/index/site3: site2 after a root rotation (new timestamp key)
- tests/fixtures/index/evil-timestamp.gix: a timestamp signed by a key root does not list
- tests/fixtures/index/old-timestamp.gix: validly signed timestamp v1 pointing at site2's snapshot
"""

from __future__ import annotations

import hashlib
import json
import shutil
import sys
import tempfile
from pathlib import Path

from cryptography.hazmat.primitives import serialization
from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey
from giii_tools import index
from giii_tools.package import Entry, build

HERE = Path(__file__).parent
ROOT = HERE.parents[2]
LIB = ROOT / "library"
NOW = 1790000000
DAY = 86400


def key(seed: int) -> Ed25519PrivateKey:
    return Ed25519PrivateKey.from_private_bytes(
        bytes((seed + i) % 256 for i in range(32))
    )


SAMPLE_PUBLISHER = key(100)


def pem(k: Ed25519PrivateKey) -> bytes:
    return k.private_bytes(
        serialization.Encoding.PEM,
        serialization.PrivateFormat.PKCS8,
        serialization.NoEncryption(),
    )


def write_keys(d: Path, ks: dict[str, Ed25519PrivateKey]) -> None:
    if d.exists():
        shutil.rmtree(d)
    d.mkdir(parents=True)
    for name, k in ks.items():
        (d / f"{name}.pem").write_bytes(pem(k))


def sample(manifest: dict, files: list[Entry]) -> bytes:
    return build(manifest, files, SAMPLE_PUBLISHER)


BASE = {
    "manifest_version": 1,
    "publisher": "giiicon-samples",
    "sdk": {"min": "0.2.0"},
    "license": "CC0-1.0",
}
HELLO = {
    **BASE,
    "id": "dev.giiicon.samples.hello",
    "type": "app",
    "name": {"en": "Hello", "ja": "ハロー"},
    "runtime": "native-builtin",
    "entry": "giii_app_main",
    "required_features": ["display"],
}
RETRO = {
    **BASE,
    "id": "dev.giiicon.samples.retro",
    "type": "theme",
    "name": {"en": "Retro", "ja": "レトロ"},
}
NIGHT = {
    **BASE,
    "id": "dev.giiicon.samples.night",
    "type": "profile",
    "name": {"en": "Night", "ja": "夜"},
    "dependencies": [
        {"id": "dev.giiicon.samples.retro", "min": "1.0.0", "below": "2.0.0"}
    ],
}


# A schema-1 theme (#23): colours, spacing, layout; no assets, so the sample stays small.
# The full sample themes with fonts and images are examples/themes/*.
RETRO_THEME = json.dumps(
    {
        "schema": 1,
        "colors": {
            "background": "#2b1a0e",
            "surface": "#3d2614",
            "text": "#ffe9c4",
            "subtext": "#d2b48a",
            "accent": "#ff8800",
            "button_text": "#1a0f05",
        },
        "spacing": {"row": 30, "padding": 6},
        "corner": 0,
        "layout": {"home": "grid", "separators": True},
    },
    separators=(",", ":"),
).encode()


def release(name: str, blob: bytes, version: str) -> dict:
    (LIB / "artifacts" / name).write_bytes(blob)
    return {
        "version": version,
        "archive": f"artifacts/{name}",
        "sha256": hashlib.sha256(blob).hexdigest(),
        "length": len(blob),
    }


def package_json(m: dict, releases: list[dict], summary: str) -> None:
    pub = SAMPLE_PUBLISHER.public_key().public_bytes(
        serialization.Encoding.Raw, serialization.PublicFormat.Raw
    )
    d = LIB / "packages" / m["id"]
    d.mkdir(parents=True, exist_ok=True)
    meta = {
        "$schema": "../../../sdk/schema/library-package.schema.json",
        "id": m["id"],
        "type": m["type"],
        "publisher": m["publisher"],
        "publisher_keys": [index.key_id(pub)],
        "summary": {"en": summary},
        "license": m["license"],
        "maintainers": ["giiicon"],
        "releases": releases,
    }
    (d / "package.json").write_text(
        json.dumps(meta, indent=2, ensure_ascii=False) + "\n"
    )


def library(with_v2: bool) -> None:
    for p in (LIB / "artifacts").glob("*.giii"):
        p.unlink()
    rel = [
        release(
            "hello-0.1.0.giii",
            sample({**HELLO, "version": "0.1.0"}, [Entry("bin/app.txt", b"hello\n")]),
            "0.1.0",
        )
    ]
    if with_v2:
        rel.append(
            release(
                "hello-0.2.0.giii",
                sample(
                    {**HELLO, "version": "0.2.0"},
                    [Entry("bin/app.txt", b"hello again\n")],
                ),
                "0.2.0",
            )
        )
    package_json(HELLO, rel, "Says hello: the smallest sample app.")
    package_json(
        RETRO,
        [
            release(
                "retro-1.0.0.giii",
                sample(
                    {**RETRO, "version": "1.0.0"},
                    [Entry("theme.json", RETRO_THEME)],
                ),
                "1.0.0",
            )
        ],
        "Warm orange accents.",
    )
    package_json(
        NIGHT,
        [
            release(
                "night-1.0.0.giii",
                sample(
                    {**NIGHT, "version": "1.0.0"},
                    [Entry("settings.json", b'{"brightness":40}')],
                ),
                "1.0.0",
            )
        ],
        "Dim screen with the Retro theme.",
    )
    revs = {"versions": [], "keys": []}
    if with_v2:
        revs["versions"].append(
            {
                "id": "dev.giiicon.samples.hello",
                "version": "0.1.0",
                "type": "app",
                "kind": "bad_version",
                "reason": "crashes on start (sample revocation)",
            }
        )
    (LIB / "revocations.json").write_text(json.dumps(revs, indent=2) + "\n")


def run(r) -> None:
    if not r.ok:
        r.print()
        sys.exit(1)


def main() -> None:
    keys_a = {
        "root0": key(1),
        "timestamp": key(2),
        "snapshot": key(3),
        "targets": key(4),
    }
    keys_b = {
        "root0": key(11),
        "timestamp": key(12),
        "snapshot": key(3),
        "targets": key(4),
    }
    tmp = Path(tempfile.mkdtemp())  # PEM files never land in the repository
    ka, kb = tmp / "keys-a", tmp / "keys-b"
    write_keys(ka, keys_a)
    write_keys(kb, keys_b)
    (LIB / "config.json").write_text(
        json.dumps(
            {"shard_size": 40, "mirrors": ["https://library.giiicon.dev/index/"]},
            indent=2,
        )
        + "\n"
    )
    for s in ("site1", "site2", "site3"):
        shutil.rmtree(HERE / s, ignore_errors=True)

    library(with_v2=False)
    run(index.init(ka, HERE / "site1", NOW))
    run(index.build(LIB, ka, HERE / "site1", now=NOW))

    library(with_v2=True)
    shutil.copytree(HERE / "site1", HERE / "site2")
    run(index.build(LIB, ka, HERE / "site2", now=NOW + DAY))

    # an old timestamp version that still points at site2's snapshot (isolates that check)
    ts2 = index.open_envelope(
        (HERE / "site2" / "timestamp.gix").read_bytes(), "timestamp"
    )[1]
    old = {**ts2, "version": 1}
    (HERE / "old-timestamp.gix").write_bytes(
        index.envelope("timestamp", old, [keys_a["timestamp"]])
    )

    shutil.copytree(HERE / "site2", HERE / "site3")
    run(index.rotate(ka, kb, HERE / "site3", NOW + 2 * DAY))
    run(index.build(LIB, kb, HERE / "site3", now=NOW + 2 * DAY))

    evil = {
        "type": "timestamp",
        "version": 99,
        "expires": NOW + 10 * DAY,
        "snapshot": {"version": 1, "length": 1, "sha256": "00" * 32},
    }
    (HERE / "evil-timestamp.gix").write_bytes(
        index.envelope("timestamp", evil, [key(66)])
    )

    # the library in the repository is the one with hello 0.2.0
    for s in ("site1", "site2", "site3"):
        rep = index.verify(
            HERE / s,
            HERE / "site1" / "root" / "1.gix",
            NOW + {"site1": 0, "site2": DAY, "site3": 2 * DAY}[s],
        )
        run(rep)
        print(s, rep.notes[-1])
    shutil.rmtree(tmp)


if __name__ == "__main__":
    main()
