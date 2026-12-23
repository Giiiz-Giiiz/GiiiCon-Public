"""`giii index`: the official library's signed index (#19, ADR-009).

The library repository holds what people edit (library/packages/<id>/package.json,
reviewed through pull requests). This module turns it into what devices read:
signed, versioned, expiring metadata in four roles, modelled on TUF's role
separation (it is NOT a TUF implementation and does not claim compliance):

  root       which keys may sign which role (threshold), rotated by chaining:
             root N+1 is signed by a threshold of root N and of itself
  timestamp  short-lived pointer to the current snapshot (hash, length)
  snapshot   versions, hashes and lengths of every catalog shard
  targets    catalog shards ("apps-0", "themes-0", ...): packages pinned by
             SHA-256 and length, revocations

Every file is a GIX1 envelope:

  0  4  "GIX1"
  4  1  role (1 root, 2 timestamp, 3 snapshot, 4 targets)
  5  1  signature count (1..8)
  6  2  0
  8  4  payload length (LE), at most MAX_LEN[role]
  12 .. payload: UTF-8 JSON
  .. count x (16-byte key id, 64-byte Ed25519 signature over DOMAIN + role + payload)

Nothing trusts a URL: a mirror can serve any byte, the device checks
signatures, versions, expiry, lengths and hashes. The device verifier is
components/giii_index; tests/fixtures/index holds sites built here.
"""

from __future__ import annotations

import hashlib
import json
import shutil
import struct
import time
import urllib.request
from collections.abc import Callable
from dataclasses import dataclass, field
from pathlib import Path

from cryptography.exceptions import InvalidSignature
from cryptography.hazmat.primitives import serialization
from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey, Ed25519PublicKey
from jsonschema import Draft202012Validator

from . import package
from .common import Report, load_json, repo_root
from .schema import validator as manifest_validator

MAGIC = b"GIX1"
DOMAIN = b"GIIICON-INDEX-V1\0"
ROLES = {"root": 1, "timestamp": 2, "snapshot": 3, "targets": 4}
MAX_LEN = {"root": 8192, "timestamp": 2048, "snapshot": 16384, "targets": 65536}
MAX_SIGS = 8
SPEC = 1
DAY = 86400
DEFAULT_EXPIRY = {
    "root": 365 * DAY,
    "timestamp": 2 * DAY,
    "snapshot": 14 * DAY,
    "targets": 60 * DAY,
}
SHARD_PREFIX = {
    "app": "apps",
    "theme": "themes",
    "profile": "profiles",
    "widget": "widgets",
    "asset": "assets",
    "extension": "extensions",
}
LIBRARY_SCHEMA = Path("sdk/schema/library-package.schema.json")
MAX_ICON = 64 * 1024


class IndexError_(Exception):
    """A rejected piece of metadata (the reason is the message)."""


def pub_raw(key: Ed25519PrivateKey) -> bytes:
    return key.public_key().public_bytes(serialization.Encoding.Raw, serialization.PublicFormat.Raw)


def key_id(pub: bytes) -> str:
    return package.key_id(pub)


def _canon(obj: dict) -> bytes:
    return json.dumps(obj, sort_keys=True, separators=(",", ":"), ensure_ascii=False).encode()


def envelope(role: str, payload: dict, keys: list[Ed25519PrivateKey]) -> bytes:
    body = _canon(payload)
    if len(body) > MAX_LEN[role]:
        raise ValueError(f"{role} metadata is {len(body)} bytes (max {MAX_LEN[role]})")
    if not 1 <= len(keys) <= MAX_SIGS:
        raise ValueError("1..8 signing keys")
    r = ROLES[role]
    out = MAGIC + struct.pack("<BBHI", r, len(keys), 0, len(body)) + body
    for k in keys:
        pub = pub_raw(k)
        out += hashlib.sha256(pub).digest()[:16] + k.sign(DOMAIN + bytes([r]) + body)
    return out


def open_envelope(blob: bytes, role: str) -> tuple[bytes, dict, list[tuple[str, bytes]]]:
    if len(blob) < 12 or blob[:4] != MAGIC:
        raise IndexError_("not a GIX1 file")
    r, n, rsv, ln = struct.unpack_from("<BBHI", blob, 4)
    if r != ROLES[role]:
        raise IndexError_(f"expected {role} metadata")
    if rsv != 0 or not 1 <= n <= MAX_SIGS or ln > MAX_LEN[role]:
        raise IndexError_("bad envelope header (size or signature count)")
    if len(blob) != 12 + ln + n * 80:
        raise IndexError_("envelope length mismatch")
    body = blob[12 : 12 + ln]
    sigs = []
    for i in range(n):
        p = 12 + ln + i * 80
        sigs.append(("ed25519:" + blob[p : p + 16].hex(), blob[p + 16 : p + 80]))
    try:
        payload = json.loads(body.decode("utf-8"))
    except (UnicodeDecodeError, ValueError) as e:
        raise IndexError_(f"payload is not JSON: {e}") from e
    if not isinstance(payload, dict) or payload.get("type") != role:
        raise IndexError_(f"payload type is not {role}")
    return body, payload, sigs


def check_sigs(role: str, body: bytes, sigs: list[tuple[str, bytes]], root: dict) -> None:
    spec = root["roles"][role]
    allowed = set(spec["keys"])
    good: set[str] = set()
    for kid, sig in sigs:
        if kid not in allowed or kid in good:
            continue
        try:
            Ed25519PublicKey.from_public_bytes(bytes.fromhex(root["keys"][kid])).verify(
                sig, DOMAIN + bytes([ROLES[role]]) + body
            )
        except (InvalidSignature, ValueError, KeyError):
            continue
        good.add(kid)
    if len(good) < spec["threshold"]:
        raise IndexError_(f"{role}: {len(good)} valid signature(s), {spec['threshold']} required")


# --- keys -------------------------------------------------------------------------------------


@dataclass
class Keys:
    root: list[Ed25519PrivateKey]
    timestamp: Ed25519PrivateKey
    snapshot: Ed25519PrivateKey
    targets: Ed25519PrivateKey

    @staticmethod
    def load(d: Path, need_root: bool = True) -> Keys:
        """Role keys of a directory; the publish job has no root key (it stays offline)."""
        roots = sorted(d.glob("root*.pem"))
        if need_root and not roots:
            raise ValueError(f"no root*.pem in {d}")
        return Keys(
            [package.load_key(p) for p in roots],
            package.load_key(d / "timestamp.pem"),
            package.load_key(d / "snapshot.pem"),
            package.load_key(d / "targets.pem"),
        )

    @staticmethod
    def generate(d: Path, roots: int = 1) -> None:
        d.mkdir(parents=True, exist_ok=True)
        for name in [f"root{i}" for i in range(roots)] + ["timestamp", "snapshot", "targets"]:
            package.keygen(d / f"{name}.pem")


def root_payload(keys: Keys, version: int, expires: int, threshold: int = 1) -> dict:
    allk: dict[str, str] = {}

    def ids(ks: list[Ed25519PrivateKey]) -> list[str]:
        out = []
        for k in ks:
            raw = pub_raw(k)
            kid = "ed25519:" + hashlib.sha256(raw).digest()[:16].hex()
            allk[kid] = raw.hex()
            out.append(kid)
        return out

    roles = {
        "root": {"keys": ids(keys.root), "threshold": threshold},
        "timestamp": {"keys": ids([keys.timestamp]), "threshold": 1},
        "snapshot": {"keys": ids([keys.snapshot]), "threshold": 1},
        "targets": {"keys": ids([keys.targets]), "threshold": 1},
    }
    return {
        "type": "root",
        "spec": SPEC,
        "version": version,
        "expires": expires,
        "keys": allk,
        "roles": roles,
    }


# --- library (what people edit) ---------------------------------------------------------------


@dataclass
class Release:
    meta: dict
    pkg: dict  # package.json
    blob: bytes
    parsed: package.Parsed


def _library_validator(root: Path) -> Draft202012Validator:
    schema = load_json(root / LIBRARY_SCHEMA)
    Draft202012Validator.check_schema(schema)
    return Draft202012Validator(schema)


def _semver(v: str) -> tuple[int, int, int]:
    core = v.split("-")[0].split("+")[0]
    a, b, c = core.split(".")
    return int(a), int(b), int(c)


def _fetch(release: dict, lib: Path, artifacts: Path | None, online: bool) -> bytes:
    sha = release["sha256"]
    if "archive" in release:
        return (lib / release["archive"]).read_bytes()
    if artifacts is not None and (artifacts / f"{sha}.giii").exists():
        return (artifacts / f"{sha}.giii").read_bytes()
    if online and "url" in release:
        with urllib.request.urlopen(release["url"], timeout=60) as r:  # noqa: S310 - pinned hash
            return r.read(release["length"] + 1)
    raise ValueError(f"artifact {sha} not available (give --artifacts or --online)")


def load_library(
    lib: Path, r: Report, artifacts: Path | None = None, online: bool = False
) -> list[Release]:
    """Every check a pull request must pass; no keys involved."""
    root = repo_root()
    lv = _library_validator(root)
    mv = manifest_validator(root)
    out: list[Release] = []
    for pj in sorted((lib / "packages").glob("*/package.json")):
        meta = load_json(pj)
        where = pj.relative_to(lib).as_posix()
        errs = [
            f"{where}: {'/'.join(map(str, e.absolute_path))}: {e.message}"
            for e in lv.iter_errors(meta)
        ]
        if pj.parent.name != meta.get("id"):
            errs.append(f"{where}: directory name must equal the id")
        for e in errs:
            r.error(e)
        if errs:
            continue
        for rel in meta["releases"]:
            tag = f"{meta['id']} {rel['version']}"
            try:
                blob = _fetch(rel, lib, artifacts, online)
            except (OSError, ValueError) as e:
                r.error(f"{tag}: {e}")
                continue
            if len(blob) != rel["length"] or hashlib.sha256(blob).hexdigest() != rel["sha256"]:
                r.error(f"{tag}: archive does not match the pinned sha256/length")
                continue
            try:
                parsed = package.parse(blob)
            except Exception as e:  # noqa: BLE001 - any parse failure rejects the artifact
                r.error(f"{tag}: invalid package: {e}")
                continue
            m = parsed.manifest
            for e in mv.iter_errors(m):
                r.error(f"{tag}: manifest: {e.message}")
            if (m.get("id"), m.get("version"), m.get("type")) != (
                meta["id"],
                rel["version"],
                meta["type"],
            ):
                r.error(f"{tag}: manifest id/version/type differ from package.json")
            if parsed.key is None:
                r.error(f"{tag}: official packages must be signed")
            if meta["type"] == "extension" and not rel.get("reviewed", False):
                r.error(f"{tag}: native extensions are listed only after staff review")
            elif parsed.key not in meta["publisher_keys"]:
                r.error(f"{tag}: signed by {parsed.key}, not a key listed for the publisher")
            out.append(Release(rel, meta, blob, parsed))
    # dependencies resolve inside the index only
    have: dict[str, list[str]] = {}
    for x in out:
        have.setdefault(x.pkg["id"], []).append(x.meta["version"])
    for x in out:
        for d in x.parsed.manifest.get("dependencies", []):
            vs = [
                v
                for v in have.get(d["id"], [])
                if _semver(v) >= _semver(d["min"])
                and ("below" not in d or _semver(v) < _semver(d["below"]))
            ]
            if not vs:
                r.error(
                    f"{x.pkg['id']} {x.meta['version']}: dependency {d['id']} "
                    f">= {d['min']} is not in the official index"
                )
    seen: set[tuple[str, str]] = set()
    for x in out:
        k = (x.pkg["id"], x.meta["version"])
        if k in seen:
            r.error(f"{k[0]} {k[1]}: listed twice")
        seen.add(k)
    return out


def check(lib: Path, artifacts: Path | None = None, online: bool = False) -> Report:
    r = Report("index:check")
    rel = load_library(lib, r, artifacts, online)
    for f in ("config.json", "revocations.json"):
        if not (lib / f).exists():
            r.error(f"library/{f} is missing")
    r.note(f"{len(rel)} release(s) checked")
    return r


# --- build (publish job only: keys) -----------------------------------------------------------


def _entry(x: Release, cfg: dict) -> dict:
    m = x.parsed.manifest
    e = {
        "id": m["id"],
        "type": m["type"],
        "version": m["version"],
        "publisher": m["publisher"],
        "key": x.parsed.key,
        "name": m["name"].get("en", m["id"])[:64],
        "summary": x.pkg.get("summary", {}).get("en", "")[:160],
        "sha256": x.meta["sha256"],
        "length": x.meta["length"],
        "path": f"blobs/{x.meta['sha256']}.giii",
        "sdk_min": m["sdk"]["min"],
        "features": m.get("required_features", []),
        "permissions": m.get("permissions", []),
        "deps": [
            {k: d[k] for k in ("id", "min", "below") if k in d} for d in m.get("dependencies", [])
        ],
        "reviewed": bool(x.meta.get("reviewed", False)),
    }
    if "runtime" in m:
        e["runtime"] = m["runtime"]
    if "url" in x.meta:
        e["urls"] = [x.meta["url"]]  # extra source; still pinned by hash and length
    if "icon" in x.pkg:
        e["icon"] = x.pkg["icon"]["sha256"]
    return e


def _read_site(site: Path, name: str) -> bytes | None:
    p = site / name
    return p.read_bytes() if p.exists() else None


def init(keys_dir: Path, site: Path, now: int | None = None, threshold: int = 1) -> Report:
    r = Report("index:init")
    now = int(now or time.time())
    keys = Keys.load(keys_dir)
    root = root_payload(keys, 1, now + DEFAULT_EXPIRY["root"], threshold)
    (site / "root").mkdir(parents=True, exist_ok=True)
    (site / "root" / "1.gix").write_bytes(envelope("root", root, keys.root))
    r.note(f"root v1 written; embed {site / 'root' / '1.gix'} as the device's trust anchor")
    return r


def rotate(
    old_dir: Path, new_dir: Path, site: Path, now: int | None = None, threshold: int = 1
) -> Report:
    """Root N+1: signed by the old root keys and by the new ones (devices check both)."""
    r = Report("index:rotate")
    now = int(now or time.time())
    cur = _latest_root(site)
    old, new = Keys.load(old_dir), Keys.load(new_dir)
    payload = root_payload(new, cur["version"] + 1, now + DEFAULT_EXPIRY["root"], threshold)
    blob = envelope("root", payload, old.root + new.root)
    (site / "root" / f"{payload['version']}.gix").write_bytes(blob)
    r.note(f"root v{payload['version']} written (signed by old and new root keys)")
    return r


def _latest_root(site: Path) -> dict:
    vs = sorted(int(p.stem) for p in (site / "root").glob("*.gix"))
    if not vs:
        raise ValueError("site has no root metadata (run `giii index init`)")
    return open_envelope((site / "root" / f"{vs[-1]}.gix").read_bytes(), "root")[1]


def build(
    lib: Path,
    keys_dir: Path,
    site: Path,
    artifacts: Path | None = None,
    online: bool = False,
    now: int | None = None,
    expiry: dict[str, int] | None = None,
) -> Report:
    r = Report("index:build")
    releases = load_library(lib, r, artifacts, online)
    if not r.ok:
        return r
    now = int(now or time.time())
    exp = {**DEFAULT_EXPIRY, **(expiry or {})}
    cfg = load_json(lib / "config.json")
    revs = load_json(lib / "revocations.json")
    keys = Keys.load(keys_dir, need_root=False)
    root = _latest_root(site)
    for role in ("timestamp", "snapshot", "targets"):
        kid = "ed25519:" + hashlib.sha256(pub_raw(getattr(keys, role))).digest()[:16].hex()
        if kid not in root["roles"][role]["keys"]:
            r.error(f"{role} key {kid} is not authorised by root v{root['version']}")
    if not r.ok:
        return r
    # previous state, so versions only move forward
    old_snap: dict = {"version": 0, "shards": []}
    ts = _read_site(site, "timestamp.gix")
    if ts:
        snapv = open_envelope(ts, "timestamp")[1]["snapshot"]["version"]
        sb = _read_site(site, f"snapshot/{snapv}.gix")
        if sb:
            old_snap = open_envelope(sb, "snapshot")[1]
    old_shards = {s["name"]: s for s in old_snap["shards"]}

    per = int(cfg.get("shard_size", 40))
    groups: dict[str, list[dict]] = {}
    for x in sorted(
        releases, key=lambda x: (x.pkg["type"], x.pkg["id"], _semver(x.meta["version"]))
    ):
        groups.setdefault(SHARD_PREFIX[x.pkg["type"]], []).append(_entry(x, cfg))
    (site / "targets").mkdir(parents=True, exist_ok=True)
    (site / "snapshot").mkdir(parents=True, exist_ok=True)
    (site / "blobs").mkdir(parents=True, exist_ok=True)
    (site / "icons").mkdir(parents=True, exist_ok=True)
    shards = []
    names: list[tuple[str, list[dict]]] = []
    for prefix, entries in sorted(groups.items()):
        for i in range(0, len(entries), per):
            names.append((f"{prefix}-{i // per}", entries[i : i + per]))
    if not names:
        names.append(("apps-0", []))
    for name, entries in names:
        revoked = [
            v
            for v in revs.get("versions", [])
            if SHARD_PREFIX.get(v.get("type", "app")) == name.split("-")[0]
        ]
        body = {"type": "targets", "name": name, "packages": entries, "revoked": revoked}
        prev = old_shards.get(name)
        version = 1
        if prev:
            version = prev["version"] + 1
            pb = _read_site(site, f"targets/{name}.{prev['version']}.gix")
            if pb:
                p = open_envelope(pb, "targets")[1]
                same = {k: v for k, v in p.items() if k not in ("version", "expires")} == body
                fresh = p["expires"] - now > exp["targets"] // 2  # re-sign before it runs out
                if same and fresh:
                    version = prev["version"]
        payload = {**body, "version": version, "expires": now + exp["targets"]}
        fn = site / "targets" / f"{name}.{version}.gix"
        if not fn.exists():
            fn.write_bytes(envelope("targets", payload, [keys.targets]))
        blob = fn.read_bytes()
        shards.append(
            {
                "name": name,
                "version": version,
                "length": len(blob),
                "sha256": hashlib.sha256(blob).hexdigest(),
            }
        )
    for x in releases:
        dst = site / "blobs" / f"{x.meta['sha256']}.giii"
        if not dst.exists():
            dst.write_bytes(x.blob)
        if "icon" in x.pkg:
            icon = (lib / "packages" / x.pkg["id"] / x.pkg["icon"]["file"]).read_bytes()
            if len(icon) > MAX_ICON or hashlib.sha256(icon).hexdigest() != x.pkg["icon"]["sha256"]:
                r.error(f"{x.pkg['id']}: icon does not match its pinned sha256 (or > 64 KB)")
                return r
            (site / "icons" / f"{x.pkg['icon']['sha256']}.png").write_bytes(icon)
    snap_body = {
        "shards": shards,
        "revoked_keys": revs.get("keys", []),
        "mirrors": cfg.get("mirrors", []),
    }
    sv = old_snap["version"] + 1  # every publish re-signs the snapshot (fresh expiry)
    snap = {"type": "snapshot", **snap_body, "version": sv, "expires": now + exp["snapshot"]}
    sblob = envelope("snapshot", snap, [keys.snapshot])
    (site / f"snapshot/{sv}.gix").write_bytes(sblob)
    tsv = (open_envelope(ts, "timestamp")[1]["version"] if ts else 0) + 1
    tsp = {
        "type": "timestamp",
        "version": tsv,
        "expires": now + exp["timestamp"],
        "snapshot": {
            "version": sv,
            "length": len(sblob),
            "sha256": hashlib.sha256(sblob).hexdigest(),
        },
    }
    (site / "timestamp.gix").write_bytes(envelope("timestamp", tsp, [keys.timestamp]))
    r.note(f"{len(releases)} release(s), {len(shards)} shard(s), snapshot v{sv}, timestamp v{tsv}")
    return r


# --- reference client (what the device does) ------------------------------------------------


@dataclass
class TrustState:
    root: dict
    root_blob: bytes
    timestamp: dict | None = None
    snapshot: dict | None = None
    shards: dict[str, dict] = field(default_factory=dict)


def _expired(meta: dict, now: int) -> bool:
    return int(meta["expires"]) < now


def refresh(fetch: Callable[[str, int], bytes], state: TrustState, now: int) -> TrustState:
    """Updates `state` from a site; raises IndexError_ and leaves `state` unchanged on rejection."""
    root, root_blob = state.root, state.root_blob
    for _ in range(16):  # root chain
        try:
            blob = fetch(f"root/{root['version'] + 1}.gix", MAX_LEN["root"] + 12 + 8 * 80)
        except FileNotFoundError:
            break
        body, new, sigs = open_envelope(blob, "root")
        check_sigs("root", body, sigs, root)  # the old root vouches for it
        check_sigs("root", body, sigs, new)  # and it vouches for itself
        if new["version"] != root["version"] + 1:
            raise IndexError_("root version is not the next one")
        rotated = {
            r: new["roles"][r]["keys"] != root["roles"][r]["keys"]
            for r in ("timestamp", "snapshot")
        }
        root, root_blob = new, blob
        if rotated["timestamp"] or rotated["snapshot"]:
            state = TrustState(root, root_blob)  # fast-forward recovery: forget pins
    if _expired(root, now):
        raise IndexError_("root metadata expired")
    tblob = fetch("timestamp.gix", MAX_LEN["timestamp"] + 12 + MAX_SIGS * 80)
    body, ts, sigs = open_envelope(tblob, "timestamp")
    check_sigs("timestamp", body, sigs, root)
    if state.timestamp and ts["version"] < state.timestamp["version"]:
        raise IndexError_("timestamp rollback")
    if _expired(ts, now):
        raise IndexError_("timestamp expired")
    sref = ts["snapshot"]
    snap = state.snapshot
    if (
        not snap
        or snap["version"] != sref["version"]
        or state.timestamp is None
        or (state.timestamp["snapshot"]["sha256"] != sref["sha256"])
    ):
        sblob = fetch(f"snapshot/{sref['version']}.gix", sref["length"])
        if len(sblob) != sref["length"] or hashlib.sha256(sblob).hexdigest() != sref["sha256"]:
            raise IndexError_("snapshot does not match the timestamp")
        body, snap, sigs = open_envelope(sblob, "snapshot")
        check_sigs("snapshot", body, sigs, root)
        if snap["version"] != sref["version"]:
            raise IndexError_("snapshot version differs from the timestamp")
        if state.snapshot and snap["version"] < state.snapshot["version"]:
            raise IndexError_("snapshot rollback")
        if state.snapshot:
            old = {s["name"]: s["version"] for s in state.snapshot["shards"]}
            for s in snap["shards"]:
                if s["name"] in old and s["version"] < old[s["name"]]:
                    raise IndexError_(f"shard {s['name']} rollback")
    if _expired(snap, now):
        raise IndexError_("snapshot expired")
    shards: dict[str, dict] = {}
    for s in snap["shards"]:
        cur = state.shards.get(s["name"])
        if cur and cur["version"] == s["version"] and cur.get("_sha256") == s["sha256"]:
            shards[s["name"]] = cur
            continue
        blob = fetch(f"targets/{s['name']}.{s['version']}.gix", s["length"])
        if len(blob) != s["length"] or hashlib.sha256(blob).hexdigest() != s["sha256"]:
            raise IndexError_(f"shard {s['name']} does not match the snapshot")
        body, t, sigs = open_envelope(blob, "targets")
        check_sigs("targets", body, sigs, root)
        if t["name"] != s["name"] or t["version"] != s["version"]:
            raise IndexError_(f"shard {s['name']} name/version mismatch")
        t["_sha256"] = s["sha256"]
        shards[s["name"]] = t
    for t in shards.values():
        if _expired(t, now):
            raise IndexError_(f"shard {t['name']} expired")
    return TrustState(root, root_blob, ts, snap, shards)


def find(state: TrustState, pkg_id: str) -> list[dict]:
    return [p for t in state.shards.values() for p in t["packages"] if p["id"] == pkg_id]


def download(fetch: Callable[[str, int], bytes], entry: dict) -> bytes:
    blob = fetch(entry["path"], entry["length"])
    if len(blob) != entry["length"] or hashlib.sha256(blob).hexdigest() != entry["sha256"]:
        raise IndexError_(f"{entry['id']} {entry['version']}: archive does not match the index")
    return blob


def dir_fetcher(site: Path) -> Callable[[str, int], bytes]:
    def fetch(name: str, max_len: int) -> bytes:
        p = site / name
        if not p.exists():
            raise FileNotFoundError(name)
        with p.open("rb") as f:
            data = f.read(max_len + 1)
        if len(data) > max_len:
            raise IndexError_(f"{name}: larger than {max_len} bytes")
        return data

    return fetch


def verify(site: Path, root_path: Path, now: int | None = None) -> Report:
    """Runs the device's algorithm against a site (CI and the publish job use it)."""
    r = Report("index:verify")
    blob = root_path.read_bytes()
    try:
        body, root, sigs = open_envelope(blob, "root")
        check_sigs("root", body, sigs, root)
        st = refresh(dir_fetcher(site), TrustState(root, blob), int(now or time.time()))
        n = 0
        for t in st.shards.values():
            for e in t["packages"]:
                download(dir_fetcher(site), e)
                n += 1
        r.note(
            f"root v{st.root['version']}, snapshot v{st.snapshot['version']}, "
            f"{len(st.shards)} shard(s), {n} archive(s) verified"
        )
    except (IndexError_, OSError, ValueError, KeyError) as e:
        r.error(str(e))
    return r


def copy_site(src: Path, dst: Path) -> None:
    shutil.copytree(src, dst, dirs_exist_ok=True)
