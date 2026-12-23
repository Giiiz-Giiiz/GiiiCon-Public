"""`giii pack` / `giii verify` / `giii keygen`: GPK1 package containers (ADR-004).

The device verifier (components/giii_pkg) and this module must agree byte for
byte; tests/fixtures/packages holds golden packages produced here and checked
by the C tests.
"""

from __future__ import annotations

import hashlib
import json
import re
import struct
from dataclasses import dataclass
from pathlib import Path

from cryptography.hazmat.primitives import serialization
from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey, Ed25519PublicKey

from .common import Report, repo_root
from .schema import validator

MAGIC = b"GPK1"
SIG_MAGIC = b"GSG1"
SIG_DOMAIN = b"GIIICON-PKG-V1\0"
HEADER = struct.Struct("<4sHHIIII8s")
MAX_MANIFEST = 16 * 1024
MAX_ENTRIES = 1024
SEGMENT = re.compile(r"^[a-z0-9_. -]+$")
RESERVED = {"con", "prn", "aux", "nul", "com1", "com2", "com3", "com4", "lpt1", "lpt2", "lpt3"}


def check_path(rel: str) -> None:
    if not rel or len(rel) > 96 or rel.startswith("/") or rel != rel.lower():
        raise ValueError(f"invalid package path {rel!r}")
    parts = rel.split("/")
    if len(parts) > 6:
        raise ValueError(f"path too deep: {rel!r}")
    for seg in parts:
        if (
            seg in ("", ".", "..")
            or not SEGMENT.match(seg)
            or seg[-1] in ". "
            or seg[0] == " "
            or seg.split(".")[0] in RESERVED
        ):
            raise ValueError(f"invalid path segment {seg!r} in {rel!r}")


def key_id(public_raw: bytes) -> str:
    return "ed25519:" + hashlib.sha256(public_raw).digest()[:16].hex()


def canonical_manifest(manifest: dict) -> bytes:
    data = json.dumps(manifest, sort_keys=True, separators=(",", ":"), ensure_ascii=False)
    return data.encode("utf-8")


@dataclass
class Entry:
    path: str
    data: bytes


def build(manifest: dict, entries: list[Entry], key: Ed25519PrivateKey | None = None) -> bytes:
    mbytes = canonical_manifest(manifest)
    if len(mbytes) > MAX_MANIFEST:
        raise ValueError("manifest too large")
    entries = sorted(entries, key=lambda e: e.path)
    seen: set[str] = set()
    index = bytearray()
    offset = 0
    for e in entries:
        check_path(e.path)
        if e.path in seen:
            raise ValueError(f"duplicate path {e.path}")
        seen.add(e.path)
        p = e.path.encode()
        index += struct.pack("<H", len(p)) + p
        index += struct.pack("<II", offset, len(e.data)) + hashlib.sha256(e.data).digest()
        offset += len(e.data)
    if len(entries) > MAX_ENTRIES:
        raise ValueError("too many entries")
    header = HEADER.pack(MAGIC, 1, 0, len(mbytes), len(entries), len(index), offset, bytes(8))
    body = header + mbytes + bytes(index) + b"".join(e.data for e in entries)
    if key is None:
        return body
    signed = SIG_DOMAIN + hashlib.sha256(header + mbytes + bytes(index)).digest()
    pub = key.public_key().public_bytes(serialization.Encoding.Raw, serialization.PublicFormat.Raw)
    return body + SIG_MAGIC + struct.pack("<HH", 1, 0) + pub + key.sign(signed)


@dataclass
class Parsed:
    manifest: dict
    entries: dict[str, bytes]
    key: str | None
    sha256: str


def parse(blob: bytes) -> Parsed:
    if len(blob) < HEADER.size:
        raise ValueError("truncated header")
    magic, ver, flags, mlen, count, ilen, plen, rsv = HEADER.unpack_from(blob)
    if magic != MAGIC or ver != 1 or flags != 0 or rsv != bytes(8):
        raise ValueError("not a GPK1 v1 package")
    if mlen > MAX_MANIFEST or count > MAX_ENTRIES:
        raise ValueError("limits exceeded")
    pos = HEADER.size
    mbytes = blob[pos : pos + mlen]
    pos += mlen
    index = blob[pos : pos + ilen]
    pos += ilen
    payload_start = pos
    end = payload_start + plen
    if len(mbytes) != mlen or len(index) != ilen or end > len(blob):
        raise ValueError("truncated")
    entries: dict[str, bytes] = {}
    ip = 0
    expect = 0
    for _ in range(count):
        (n,) = struct.unpack_from("<H", index, ip)
        ip += 2
        path = index[ip : ip + n].decode()
        ip += n
        off, size = struct.unpack_from("<II", index, ip)
        ip += 8
        digest = index[ip : ip + 32]
        ip += 32
        check_path(path)
        if off != expect or path in entries:
            raise ValueError("non-contiguous or duplicate entry")
        data = blob[payload_start + off : payload_start + off + size]
        if len(data) != size or hashlib.sha256(data).digest() != digest:
            raise ValueError(f"payload hash mismatch: {path}")
        entries[path] = data
        expect += size
    if ip != ilen or expect != plen:
        raise ValueError("index does not match payload")
    key = None
    rest = blob[end:]
    if rest:
        if len(rest) != 4 + 4 + 32 + 64 or rest[:4] != SIG_MAGIC:
            raise ValueError("trailing data")
        alg, _ = struct.unpack_from("<HH", rest, 4)
        pub, sig = rest[8:40], rest[40:104]
        if alg != 1:
            raise ValueError("unknown signature algorithm")
        signed = SIG_DOMAIN + hashlib.sha256(blob[:payload_start]).digest()
        Ed25519PublicKey.from_public_bytes(pub).verify(sig, signed)
        key = key_id(pub)
    manifest = json.loads(mbytes)
    return Parsed(manifest, entries, key, hashlib.sha256(blob).hexdigest())


def load_key(path: Path) -> Ed25519PrivateKey:
    key = serialization.load_pem_private_key(path.read_bytes(), password=None)
    if not isinstance(key, Ed25519PrivateKey):
        raise ValueError("not an Ed25519 key")
    return key


def keygen(path: Path) -> str:
    key = Ed25519PrivateKey.generate()
    path.write_bytes(
        key.private_bytes(
            serialization.Encoding.PEM,
            serialization.PrivateFormat.PKCS8,
            serialization.NoEncryption(),
        )
    )
    path.chmod(0o600)
    pub = key.public_key().public_bytes(serialization.Encoding.Raw, serialization.PublicFormat.Raw)
    return key_id(pub)


def pack_dir(src: Path, out: Path, key_path: Path | None) -> Report:
    r = Report("pack")
    manifest_path = src / "manifest.json"
    manifest = json.loads(manifest_path.read_text())
    manifest.pop("$schema", None)
    errs = [e.message for e in validator(repo_root()).iter_errors(manifest)]
    for e in errs:
        r.error(f"manifest: {e}")
    if errs:
        return r
    entries = []
    for f in sorted(src.rglob("*")):
        if f.is_file() and f != manifest_path:
            entries.append(Entry(f.relative_to(src).as_posix(), f.read_bytes()))
    try:
        blob = build(manifest, entries, load_key(key_path) if key_path else None)
    except ValueError as e:
        r.error(str(e))
        return r
    out.write_bytes(blob)
    p = parse(blob)
    r.note(f"wrote {out} ({len(blob)} bytes, {len(entries)} files, sha256 {p.sha256})")
    r.note(f"publisher key: {p.key or 'unsigned (local instance)'}")
    return r


def verify_file(path: Path) -> Report:
    r = Report("verify")
    try:
        p = parse(path.read_bytes())
    except Exception as e:  # noqa: BLE001 - report every kind of rejection
        r.error(f"{path}: {e}")
        return r
    r.note(f"{p.manifest.get('id')} {p.manifest.get('version')} ({p.manifest.get('type')})")
    r.note(f"files: {len(p.entries)}, key: {p.key or 'unsigned'}, sha256: {p.sha256}")
    return r
