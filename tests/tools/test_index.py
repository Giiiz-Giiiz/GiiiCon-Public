"""The signed index (#19): what the reference client must refuse."""

import hashlib
import json
import shutil
import struct

import pytest
from giii_tools import index

NOW = 1790000000
DAY = 86400


@pytest.fixture
def fx(repo):
    return repo / "tests" / "fixtures" / "index"


def trusted(fx):
    blob = (fx / "site1" / "root" / "1.gix").read_bytes()
    return index.TrustState(index.open_envelope(blob, "root")[1], blob)


def test_fresh_device_follows_updates_and_rotation(fx):
    st = index.refresh(index.dir_fetcher(fx / "site1"), trusted(fx), NOW)
    assert {p["id"] for t in st.shards.values() for p in t["packages"]} == {
        "dev.giiicon.samples.hello",
        "dev.giiicon.samples.retro",
        "dev.giiicon.samples.night",
    }
    st = index.refresh(index.dir_fetcher(fx / "site2"), st, NOW + DAY)
    assert sorted(
        p["version"] for p in index.find(st, "dev.giiicon.samples.hello")
    ) == ["0.1.0", "0.2.0"]
    revoked = [r for t in st.shards.values() for r in t["revoked"]]
    assert revoked[0]["version"] == "0.1.0"
    st = index.refresh(index.dir_fetcher(fx / "site3"), st, NOW + 2 * DAY)
    assert st.root["version"] == 2


def test_rollback_expiry_and_foreign_keys(fx, tmp_path):
    st = index.refresh(index.dir_fetcher(fx / "site2"), trusted(fx), NOW + DAY)
    with pytest.raises(index.IndexError_, match="rollback"):
        index.refresh(index.dir_fetcher(fx / "site1"), st, NOW + DAY)
    with pytest.raises(index.IndexError_, match="expired"):
        index.refresh(index.dir_fetcher(fx / "site1"), trusted(fx), NOW + 3 * DAY)
    site = tmp_path / "s"
    shutil.copytree(fx / "site1", site)
    shutil.copy(fx / "evil-timestamp.gix", site / "timestamp.gix")
    with pytest.raises(index.IndexError_, match="valid signature"):
        index.refresh(index.dir_fetcher(site), trusted(fx), NOW)


def test_tampered_metadata_and_archive(fx, tmp_path):
    site = tmp_path / "s"
    shutil.copytree(fx / "site1", site)
    shard = next((site / "targets").glob("apps-0.*.gix"))
    b = bytearray(shard.read_bytes())
    b[40] ^= 1
    shard.write_bytes(bytes(b))
    with pytest.raises(index.IndexError_, match="does not match the snapshot"):
        index.refresh(index.dir_fetcher(site), trusted(fx), NOW)
    st = index.refresh(index.dir_fetcher(fx / "site1"), trusted(fx), NOW)
    e = index.find(st, "dev.giiicon.samples.hello")[0]
    blob = site / e["path"]
    b = bytearray(blob.read_bytes())
    b[-1] ^= 1
    blob.write_bytes(bytes(b))
    with pytest.raises(index.IndexError_, match="archive does not match"):
        index.download(index.dir_fetcher(site), e)


def test_huge_and_malformed_envelopes():
    big = index.MAGIC + struct.pack("<BBHI", 2, 1, 0, 1 << 20)
    with pytest.raises(index.IndexError_, match="bad envelope"):
        index.open_envelope(big + bytes(80), "timestamp")
    with pytest.raises(ValueError, match="max"):
        index.envelope("timestamp", {"type": "timestamp", "pad": "x" * 4000}, [_key()])


def _key():
    from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey

    return Ed25519PrivateKey.generate()


def test_rotation_needs_the_old_root(fx, tmp_path):
    site = tmp_path / "s"
    shutil.copytree(fx / "site2", site)
    from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey

    def seed(n):  # the same TEST-ONLY seeds as tests/fixtures/index/generate.py
        return Ed25519PrivateKey.from_private_bytes(
            bytes((n + i) % 256 for i in range(32))
        )

    new = index.Keys([seed(11)], seed(12), seed(3), seed(4))
    root2 = index.root_payload(new, 2, NOW + 100 * DAY)
    (site / "root" / "2.gix").write_bytes(index.envelope("root", root2, new.root))
    with pytest.raises(index.IndexError_, match="root"):
        index.refresh(index.dir_fetcher(site), trusted(fx), NOW + DAY)


def test_pull_request_checks(repo, tmp_path):
    lib = tmp_path / "library"
    shutil.copytree(repo / "library", lib)
    assert index.check(lib).ok
    dep = tmp_path / "dep"
    shutil.copytree(repo / "library", dep)
    shutil.rmtree(dep / "packages" / "dev.giiicon.samples.retro")
    assert any("not in the official index" in e for e in index.check(dep).errors)
    pj = lib / "packages" / "dev.giiicon.samples.night" / "package.json"
    meta = json.loads(pj.read_text())
    meta["releases"][0]["sha256"] = hashlib.sha256(b"other").hexdigest()
    pj.write_text(json.dumps(meta))
    r = index.check(lib)
    assert any("pinned sha256" in e for e in r.errors)
    shutil.rmtree(lib / "packages" / "dev.giiicon.samples.retro")
    shutil.rmtree(lib / "packages" / "dev.giiicon.samples.night")
    hello = lib / "packages" / "dev.giiicon.samples.hello" / "package.json"
    meta = json.loads(hello.read_text())
    meta["publisher_keys"] = ["ed25519:" + "0" * 32]
    hello.write_text(json.dumps(meta))
    assert any("not a key listed" in e for e in index.check(lib).errors)
