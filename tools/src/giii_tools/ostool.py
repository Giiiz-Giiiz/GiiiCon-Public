"""`giii os`: signed OS images (GOS1), the development OS key and release bundles (#28).

    giii os pack build/fw-development/artifacts --out os.gos [--key os-key.pem]
    giii os verify os.gos [--pub HEX]
    giii os devkey [--check]        # the development key's public half in the firmware
    giii os release --profile release --out dist/ [--key os-key.pem]

The OS key is not a package / publisher key (ADR-006). Without --key, images are signed
with the development key, whose private half is derived from a published seed: anyone can
sign with it, so only development and hardware-test firmware trust it, never release.
"""

from __future__ import annotations

import hashlib
import json
import shutil
import struct
import subprocess
from dataclasses import dataclass
from pathlib import Path

from cryptography.hazmat.primitives import serialization
from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey, Ed25519PublicKey

from .common import Report, load_json, load_lock, repo_root

HEADER_LEN = 224
MAGIC = b"GOS1"
DEV_SEED = hashlib.sha256(
    b"GiiiCon development OS key v1 - public, never trusted by release"
).digest()
DEV_KEY_HEADER = Path("components/giii_ota/include/giii/ota/dev_key.h")
VERSION_FILE = Path("firmware/os-version.json")


def dev_key() -> Ed25519PrivateKey:
    return Ed25519PrivateKey.from_private_bytes(DEV_SEED)


def raw_pub(key: Ed25519PrivateKey) -> bytes:
    return key.public_key().public_bytes(serialization.Encoding.Raw, serialization.PublicFormat.Raw)


def key_id(pub: bytes) -> bytes:
    return hashlib.sha256(pub).digest()[:8]


def load_key(path: Path) -> Ed25519PrivateKey:
    key = serialization.load_pem_private_key(path.read_bytes(), password=None)
    if not isinstance(key, Ed25519PrivateKey):
        raise ValueError("not an Ed25519 key")
    return key


def _field(s: str, n: int) -> bytes:
    b = s.encode()
    if len(b) >= n:
        raise ValueError(f"{s!r} does not fit {n - 1} bytes")
    return b.ljust(n, b"\0")


def pack(
    app: bytes,
    board: str,
    version: str,
    security_version: int,
    settings_schema: int,
    build_id: str,
    key: Ed25519PrivateKey,
) -> bytes:
    if not app:
        raise ValueError("empty OS image")
    head = (
        MAGIC
        + struct.pack("<HH", HEADER_LEN, 0)
        + _field(board, 32)
        + _field(version, 24)
        + struct.pack("<III", security_version, settings_schema, len(app))
        + hashlib.sha256(app).digest()
        + _field(build_id[:31], 32)
        + key_id(raw_pub(key))
        + bytes(12)
    )
    assert len(head) == 160
    return head + key.sign(head) + app


@dataclass
class Image:
    board: str
    version: str
    security_version: int
    settings_schema: int
    image_len: int
    sha256: bytes
    build_id: str
    key_id: bytes


def _str(b: bytes) -> str:
    if b"\0" not in b:
        raise ValueError("unterminated header field")
    return b.split(b"\0", 1)[0].decode()


def parse(blob: bytes, pub: bytes | None = None) -> Image:
    """Checks what the device checks before writing (except the device's own policy)."""
    if len(blob) < HEADER_LEN or blob[:4] != MAGIC:
        raise ValueError("not a GiiiCon OS image (GOS1)")
    hlen, flags = struct.unpack_from("<HH", blob, 4)
    if hlen != HEADER_LEN or flags != 0:
        raise ValueError(f"unknown header format ({hlen}, {flags})")
    sv, schema, n = struct.unpack_from("<III", blob, 64)
    img = Image(
        _str(blob[8:40]),
        _str(blob[40:64]),
        sv,
        schema,
        n,
        blob[76:108],
        _str(blob[108:140]),
        blob[140:148],
    )
    pub = pub if pub is not None else raw_pub(dev_key())
    if key_id(pub) != img.key_id:
        raise ValueError(f"signed with key {img.key_id.hex()}, not {key_id(pub).hex()}")
    Ed25519PublicKey.from_public_bytes(pub).verify(blob[160:224], blob[:160])
    body = blob[HEADER_LEN:]
    if len(body) != n or hashlib.sha256(body).digest() != img.sha256:
        raise ValueError("the image does not match its signed length / hash")
    return img


def os_identity(root: Path) -> dict:
    return load_json(root / VERSION_FILE)


def pack_artifacts(artifacts: Path, out: Path, key_path: Path | None) -> Report:
    r = Report("os pack")
    root = repo_root()
    build = load_json(artifacts / "giii-build.json")
    ident = os_identity(root)
    apps = [
        f
        for f in build["artifacts"]
        if f.endswith(".bin") and "/" not in f and f != "ota_data_initial.bin"
    ]
    if len(apps) != 1:
        r.error(f"expected one app binary in {artifacts}, found {apps}")
        return r
    key = load_key(key_path) if key_path else dev_key()
    if key_path is None and build["profile"] == "release":
        r.warn("release firmware signed with the DEVELOPMENT key: it will refuse its own updates")
    app = (artifacts / apps[0]).read_bytes()
    blob = pack(
        app,
        build["board"]["id"],
        ident["version"],
        ident["security_version"],
        ident["settings_schema"],
        f"{(build['git']['sha'] or 'unknown')[:12]}-{build['profile']}",
        key,
    )
    out.write_bytes(blob)
    r.note(
        f"{out}: {ident['version']} (security {ident['security_version']}) for "
        f"{build['board']['id']}, {len(app)} bytes, key {key_id(raw_pub(key)).hex()}"
        f"{' (development key)' if key_path is None else ''}"
    )
    return r


def verify_file(path: Path, pub_hex: str | None) -> Report:
    r = Report(f"os verify {path.name}")
    try:
        img = parse(path.read_bytes(), bytes.fromhex(pub_hex) if pub_hex else None)
    except Exception as e:  # noqa: BLE001 - every failure is a refusal
        r.error(str(e) or type(e).__name__)
        return r
    r.note(
        f"{img.version} for {img.board}, security {img.security_version}, settings schema "
        f"{img.settings_schema}, {img.image_len} bytes, key {img.key_id.hex()}, "
        f"build {img.build_id}"
    )
    return r


def dev_key_header() -> str:
    pub = raw_pub(dev_key())
    body = ", ".join(f"0x{b:02x}" for b in pub)
    return (
        "/* Generated by `giii os devkey`; do not edit. The DEVELOPMENT OS key: its private\n"
        " * half comes from a published seed, so only development builds trust it. */\n"
        "#pragma once\n\n/* clang-format off */\n"
        f"#define GIII_OTA_DEV_KEY {{{body}}}\n/* clang-format on */\n"
    )


def devkey(check: bool) -> Report:
    r = Report("os devkey")
    path = repo_root() / DEV_KEY_HEADER
    want = dev_key_header()
    if check:
        if not path.is_file() or path.read_text() != want:
            r.error(f"{DEV_KEY_HEADER} is stale: run `giii os devkey`")
    else:
        path.write_text(want)
        r.note(f"wrote {DEV_KEY_HEADER} (key id {key_id(raw_pub(dev_key())).hex()})")
    return r


def _sha256(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def release(
    profile: str, out: Path, key_path: Path | None, build_dir: Path | None = None
) -> Report:
    """One set per release: factory image, update image, flashing tools input, recovery guide."""
    from . import fw  # needs the ESP-IDF environment only here

    r = Report(f"os release ({profile})")
    out = out.resolve()  # esptool runs with cwd=artifacts below
    root = repo_root()
    bdir = build_dir or fw.build_dir_for(root, profile)
    arts = bdir / "artifacts"
    if not (arts / "giii-build.json").is_file():
        r.error(f"no packaged build in {arts}: run `giii fw build --profile {profile}` first")
        return r
    if out.exists():
        shutil.rmtree(out)
    out.mkdir(parents=True)
    ident = os_identity(root)
    name = f"giiicon-{ident['version']}-{profile}"
    sub = pack_artifacts(arts, out / f"{name}.gos", key_path)
    sub.print()
    r.errors += sub.errors
    flasher = load_json(arts / "flasher_args.json")
    factory = out / f"{name}-factory.bin"
    cmd = fw.idf_python() + [
        "-m",
        "esptool",
        "--chip",
        load_lock(root)["board"]["target"],
        "merge_bin",
        "-o",
        str(factory),
        *flasher["write_flash_args"],
    ]
    for off, f in sorted(flasher["flash_files"].items(), key=lambda kv: int(kv[0], 16)):
        cmd += [off, str(arts / f)]
    subprocess.run(cmd, check=True, cwd=arts)
    for f in ("giii-build.json", "flasher_args.json", "sbom.spdx.json", "THIRD_PARTY_NOTICES.md"):
        if (arts / f).is_file():
            shutil.copy2(arts / f, out / f)
    shutil.copy2(root / "docs" / "os" / "recovery.md", out / "RECOVERY.md")
    sums = [f"{_sha256(p)}  {p.name}" for p in sorted(out.iterdir()) if p.is_file()]
    (out / "SHA256SUMS").write_text("\n".join(sums) + "\n")
    (out / "release.json").write_text(
        json.dumps(
            {
                "os": ident,
                "profile": profile,
                "factory": factory.name,
                "update": f"{name}.gos",
                "signed_with": "development key" if key_path is None else "given key",
                "flash": "esptool --chip esp32s3 write_flash 0x0 " + factory.name,
            },
            indent=2,
        )
        + "\n"
    )
    r.note(f"release set in {out}")
    return r
