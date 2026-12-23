"""sdk/lua/giii.lua lists every function the runtime registers (and nothing else)."""

import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def test_editor_definitions_match_the_runtime():
    src = (ROOT / "components/giii_lua/src/runtime.c").read_text(encoding="utf-8")
    setup = src[src.index("static int setup_state(") :]
    tables = dict(
        re.findall(
            r"static const luaL_Reg (\w+)\[\] = \{(.*?)\{NULL, NULL\}", setup, re.S
        )
    )
    names = {
        "top": "",
        "time": "time.",
        "timer": "timer.",
        "gfx": "gfx.",
        "audio": "audio.",
        "camera": "camera.",
        "sensors": "sensors.",
        "storage": "storage.",
        "usb": "usb.",
        "busf": "bus.",
        "devf": "devices.",
    }
    want = set()
    for table, prefix in names.items():
        for fn in re.findall(r'\{"(\w+)",', tables[table]):
            want.add("giii." + prefix + fn)
    stub = (ROOT / "sdk/lua/giii.lua").read_text(encoding="utf-8")
    have = set(re.findall(r"^function (giii\.[\w.]+)\(", stub, re.M))
    assert want == have, (sorted(want - have), sorted(have - want))
