"""Derives the broken ELFs from hello.elf (run by build.sh; needs only Python)."""

from __future__ import annotations

import struct
from pathlib import Path

HERE = Path(__file__).parent


def sections(elf: bytes) -> dict[str, tuple[int, int, int]]:
    """name -> (index, offset, size)"""
    (shoff,) = struct.unpack_from("<I", elf, 32)
    shnum, shstrndx = struct.unpack_from("<HH", elf, 48)
    hdr = lambda i: struct.unpack_from("<10I", elf, shoff + 40 * i)  # noqa: E731
    stroff = hdr(shstrndx)[4]
    out = {}
    for i in range(shnum):
        h = hdr(i)
        name = elf[stroff + h[0] : elf.index(b"\0", stroff + h[0])].decode()
        out[name] = (i, h[4], h[5])
    return out


def main() -> None:
    hello = (HERE / "hello.elf").read_bytes()
    sec = sections(hello)
    note = sec[".giii.abi"][1]
    plt = sec[".rela.plt"][1]

    def patched(name: str, off: int, data: bytes) -> None:
        b = bytearray(hello)
        b[off : off + len(data)] = data
        (HERE / name).write_bytes(bytes(b))

    patched("bad-major.elf", note + 4, struct.pack("<H", 2))  # built for ABI 2.x
    patched("new-minor.elf", note + 6, struct.pack("<H", 9))  # needs ABI 1.9
    patched("bad-hash.elf", note + 8, b"\xff" * 4)  # a different symbol list
    # the first JMP_SLOT becomes R_XTENSA_32 (1), which the loader does not implement
    info = struct.unpack_from("<I", hello, plt + 4)[0]
    patched("unknown-reloc.elf", plt + 4, struct.pack("<I", (info & ~0xFF) | 1))
    patched("wild-reloc.elf", plt, struct.pack("<I", 0x7FFF0000))  # writes far outside
    (HERE / "truncated.elf").write_bytes(hello[: len(hello) // 2])
    print("generated broken variants of hello.elf")


if __name__ == "__main__":
    main()
