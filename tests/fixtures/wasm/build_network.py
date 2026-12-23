"""Build the tiny network import test with only Python (no WASM toolchain)."""

from pathlib import Path


def uleb(n):
    out = bytearray()
    while True:
        b = n & 127
        n >>= 7
        out.append(b | (128 if n else 0))
        if not n:
            return bytes(out)


def sleb(n):
    out = bytearray()
    while True:
        b = n & 127
        n >>= 7
        done = (n == 0 and not b & 64) or (n == -1 and b & 64)
        out.append(b | (0 if done else 128))
        if done:
            return bytes(out)


def vector(items):
    return uleb(len(items)) + b"".join(items)


def name(s):
    b = s.encode()
    return uleb(len(b)) + b


def section(tag, body):
    return bytes([tag]) + uleb(len(body)) + body


def signature(params):
    return b"\x60" + uleb(len(params)) + params + b"\x01\x7f"


def const(n):
    return b"\x41" + sleb(n)


def call(index, args):
    return b"".join(const(n) for n in args) + b"\x10" + uleb(index)


def branch(case, body):
    return b"\x20\x01" + const(case) + b"\x46\x04\x40" + body + b"\x0b"


imports = [("net_open", 0), ("ble_apply", 1), ("net_poll", 2), ("ble_request", 3)]
module = b"\x00asm\x01\x00\x00\x00"
module += section(
    1,
    vector(
        [
            signature(b"\x7f" * 5),
            signature(b""),
            signature(b"\x7f" * 2),
            signature(b"\x7f" * 5),
            signature(b"\x7f" * 4 + b"\x7e"),
        ]
    ),
)
module += section(
    2, vector([name("giii") + name(n) + b"\x00" + uleb(t) for n, t in imports])
)
module += section(3, b"\x01\x04")
module += section(5, b"\x01\x00\x01")
module += section(
    7, vector([name("memory") + b"\x02\x00", name("giii_event") + b"\x00\x04"])
)
code = b"\x00"  # no locals
code += b"\x20\x00" + const(128) + b"\x47\x04\x40" + const(0) + b"\x0f\x0b"
code += branch(1, call(0, [1, 64, 11, 443, 15000]) + const(0) + b"\x4c\x0f")
code += branch(2, call(0, [1, -16, 11, 443, 15000]) + b"\x1a" + const(0) + b"\x0f")
code += branch(3, call(0, [257, 64, 11, 443, 15000]) + const(0) + b"\x4e\x0f")
code += branch(4, call(1, []) + const(0) + b"\x4e\x0f")
code += branch(5, call(2, [-16, 575]) + b"\x1a" + const(0) + b"\x0f")
code += branch(6, call(3, [257, 0, 0, 0, 0]) + const(0) + b"\x4e\x0f")
code += const(0) + b"\x0b"
module += section(10, vector([uleb(len(code)) + code]))
module += section(
    11, vector([b"\x00" + const(64) + b"\x0b" + uleb(11) + b"example.com"])
)
Path(__file__).with_name("network.wasm").write_bytes(module)
