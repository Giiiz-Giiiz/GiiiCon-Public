"""OS images (#28): the PC packer, its verifier and the development key the firmware trusts."""

import hashlib

import pytest
from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey

from giii_tools import ostool

APP = bytes(range(256)) * 4


def _img(**kw):
    args = dict(
        board="m5stack-cores3-lite",
        version="0.2.0",
        security_version=2,
        settings_schema=1,
        build_id="t",
        key=ostool.dev_key(),
    )
    args.update(kw)
    return ostool.pack(APP, **args)


def test_roundtrip_layout():
    blob = _img()
    assert len(blob) == ostool.HEADER_LEN + len(APP)
    img = ostool.parse(blob)
    assert (img.board, img.version, img.security_version, img.image_len) == (
        "m5stack-cores3-lite",
        "0.2.0",
        2,
        len(APP),
    )
    assert img.sha256 == hashlib.sha256(APP).digest()
    assert img.key_id == ostool.key_id(ostool.raw_pub(ostool.dev_key()))


@pytest.mark.parametrize(
    "offset", [5, 10, 45, 66, 80, 120, 150, 170, 230, len(APP) + 200]
)
def test_any_altered_byte_is_refused(offset):
    blob = bytearray(_img())
    blob[offset] ^= 1
    with pytest.raises(Exception):
        ostool.parse(bytes(blob))


def test_other_key_is_refused():
    other = Ed25519PrivateKey.from_private_bytes(bytes(32))
    blob = _img(key=other)
    with pytest.raises(ValueError, match="signed with key"):
        ostool.parse(blob)
    assert ostool.parse(blob, ostool.raw_pub(other)).version == "0.2.0"


def test_fields_must_fit():
    with pytest.raises(ValueError):
        _img(version="1.2.3-a-very-long-prerelease-name")


def test_devkey_header_is_current():
    assert ostool.devkey(check=True).ok


def test_fixtures_are_current():
    from pathlib import Path

    here = Path(__file__).parents[1] / "fixtures" / "ota"
    img = ostool.parse((here / "good.gos").read_bytes())
    assert img.board == "m5stack-cores3-lite" and img.version == "0.2.0"
