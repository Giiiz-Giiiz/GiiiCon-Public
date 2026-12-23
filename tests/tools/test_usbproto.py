"""The companion's framing must match the device's (components/giii_usb/src/proto.c)."""

from giii_tools.usbproto import DATA, REQ, SOF, Decoder, crc16, crc32, encode


def test_crc_vectors_match_the_c_side():
    assert crc16(b"123456789") == 0x29B1  # CRC-16/CCITT-FALSE
    assert crc32(b"123456789") == 0xCBF43926


def test_roundtrip_with_log_text_and_false_starts():
    d = Decoder()
    f = encode(REQ, 7, 0x10, b"{}")
    junk = b"I (12) boot: ok\r\n" + SOF + b"\x01\x01garbage!!"
    frames = d.feed(junk + f)
    assert [(x.kind, x.rid, x.cmd, x.payload) for x in frames] == [
        (REQ, 7, 0x10, b"{}")
    ]
    assert d.take_noise() == junk


def test_byte_by_byte_and_corrupt_payload():
    d = Decoder()
    f = encode(DATA, 3, 1, b"\0\0\0\0hello")
    bad = bytearray(f)
    bad[13] ^= 0xFF
    out = []
    for b in bytes(bad) + f:
        out += d.feed(bytes([b]))
    assert len(out) == 1 and out[0].payload.endswith(b"hello")
    assert d.bad == 1


def test_oversized_length_is_rejected():
    d = Decoder(max_payload=16)
    assert d.feed(encode(REQ, 1, 1, b"x" * 32)) == []
    assert d.feed(encode(REQ, 2, 1, b"ok"))[0].rid == 2
