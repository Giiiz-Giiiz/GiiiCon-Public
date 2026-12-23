"""components/lua/lstrlib_budget.c is upstream lstrlib.c plus marked lines only."""

from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
MARK = " /* giii */"


def test_derived_string_library_only_adds_marked_lines():
    upstream = (ROOT / "third_party/lua/lstrlib.c").read_text(encoding="utf-8")
    derived = (ROOT / "components/lua/lstrlib_budget.c").read_text(encoding="utf-8")
    lines = derived.splitlines(keepends=True)
    added = [x for x in lines if x.rstrip("\n").endswith(MARK)]
    assert added, "the step limit is missing"
    assert "".join(x for x in lines if not x.rstrip("\n").endswith(MARK)) == upstream
