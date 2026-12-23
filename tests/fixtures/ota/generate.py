"""Regenerate the OS image fixtures (#28): uv run --project tools python tests/fixtures/ota/generate.py

Signed with the development OS key (published seed). The C tests parse these with the
firmware's copy of that key, so the PC packer and the device parser must agree.
"""

from pathlib import Path

from giii_tools import ostool

HERE = Path(__file__).parent
APP = bytes((i * 31 + 7) & 0xFF for i in range(1000))


def main() -> None:
    k = ostool.dev_key()
    (HERE / "good.gos").write_bytes(
        ostool.pack(APP, "m5stack-cores3-lite", "0.2.0", 1, 1, "fixture", k)
    )
    (HERE / "other-board.gos").write_bytes(
        ostool.pack(APP, "m5stack-core2", "0.2.0", 1, 1, "fixture", k)
    )
    corpus = HERE.parents[1] / "fuzz" / "corpus" / "ota"
    corpus.mkdir(parents=True, exist_ok=True)
    (corpus / "good-header").write_bytes(
        (HERE / "good.gos").read_bytes()[: ostool.HEADER_LEN]
    )


if __name__ == "__main__":
    main()
