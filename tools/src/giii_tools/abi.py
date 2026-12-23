"""`giii abi`: detect changes to the public SDK API/ABI.

The public headers under sdk/include are reduced to a normalised list of
declarations (functions, typedefs, GIII_* macros) and compared with the
committed baseline sdk/abi/public_api.json.

  check   fails on any difference (CI); breaking ones are reported as such
  update  rewrites the baseline, but refuses unless the SDK version was bumped
          (major for breaking changes, or minor while major is 0 per #31)

The parser targets the restricted C subset used by public headers. Anything it
cannot classify is an error, so new constructs are noticed rather than skipped.
"""

from __future__ import annotations

import json
import re
from pathlib import Path
from typing import Any

from .common import Report, git, repo_root

VERSION_MACROS = ("GIII_SDK_VERSION_MAJOR", "GIII_SDK_VERSION_MINOR", "GIII_SDK_VERSION_PATCH")


def _strip_comments(text: str) -> str:
    text = re.sub(r"/\*.*?\*/", " ", text, flags=re.DOTALL)
    return re.sub(r"//[^\n]*", "", text)


def _norm(s: str) -> str:
    s = re.sub(r"\s+", " ", s).strip()
    s = re.sub(r"\s*([(),;{}*=\[\]])\s*", r"\1", s)
    return s


def _preprocess(text: str) -> tuple[str, dict[str, str]]:
    """Evaluate the few conditionals public headers use and collect GIII_* macros."""
    text = _strip_comments(text).replace("\\\n", " ")
    out: list[str] = []
    macros: dict[str, str] = {}
    stack: list[tuple[bool, bool]] = []  # (active, parent_active)

    def active() -> bool:
        return all(a for a, _ in stack)

    for line in text.splitlines():
        s = line.strip()
        if s.startswith("#"):
            directive = s[1:].strip()
            word = directive.split(None, 1)[0] if directive else ""
            arg = directive[len(word) :].strip()
            if word in ("if", "ifdef", "ifndef"):
                cond = "__cplusplus" not in arg
                stack.append((cond, active()))
            elif word == "elif":
                stack[-1] = (False, stack[-1][1])
            elif word == "else":
                stack[-1] = (not stack[-1][0], stack[-1][1])
            elif word == "endif":
                stack.pop()
            elif word == "define" and active():
                m = re.match(r"(\w+)(\([^)]*\))?\s*(.*)", arg)
                if m and m.group(1).startswith("GIII_") and m.group(1) not in macros:
                    macros[m.group(1) + (m.group(2) or "")] = _norm(m.group(3))
            continue
        if active():
            out.append(line)
    return "\n".join(out), macros


def _statements(code: str) -> list[str]:
    stmts, depth, cur = [], 0, []
    for ch in code:
        cur.append(ch)
        if ch == "{":
            depth += 1
        elif ch == "}":
            depth -= 1
        elif ch == ";" and depth == 0:
            stmts.append(_norm("".join(cur)))
            cur = []
    rest = _norm("".join(cur))
    if rest:
        stmts.append(rest)
    return stmts


def parse_header(text: str) -> tuple[dict[str, dict[str, str]], list[str]]:
    code, macros = _preprocess(text)
    symbols: dict[str, dict[str, str]] = {}
    errors: list[str] = []
    for name, value in macros.items():
        symbols[name] = {"kind": "macro", "decl": value}
    for stmt in _statements(code):
        body = stmt.rstrip(";")
        if body.startswith("typedef"):
            m = re.search(r"(\w+)(\[[^\]]*\])?$", body) or re.search(r"\(\*(\w+)\)", body)
            if not m:
                errors.append(f"cannot parse typedef: {stmt}")
                continue
            symbols[m.group(1)] = {"kind": "typedef", "decl": stmt}
        elif body.startswith("enum{"):
            name = re.search(r"enum\{(\w+)", body)
            if name:
                symbols[name.group(1)] = {"kind": "enum", "decl": stmt}
            else:
                errors.append(f"cannot parse public enum: {stmt}")
        elif "(" in body:
            m = re.search(r"(\w+)\(", body)
            if not m:
                errors.append(f"cannot parse declaration: {stmt}")
                continue
            symbols[m.group(1)] = {"kind": "function", "decl": stmt}
        else:
            errors.append(f"unsupported public declaration: {stmt}")
    return symbols, errors


def wasm_api(root: Path) -> tuple[dict[str, dict[str, str]], list[str]]:
    """Compare handwritten bindings against the single committed import contract."""
    header = root / "sdk/wasm/include/giii_wasm.h"
    runtime = root / "components/giii_wasm/src/runtime.c"
    rust = root / "sdk/rust/giii/src/lib.rs"
    if not all(path.is_file() for path in (header, runtime, rust)):
        return {}, []
    native = dict(
        re.findall(r'\{"([a-z][a-z0-9_]+)",\s*\(void \*\)\w+,\s*"([()iIfF]+)"', runtime.read_text())
    )
    c_imports = {}
    errors = []

    def c_type(value: str) -> str:
        if "*" in value:
            return "i"
        if re.search(r"\b(?:u?int64_t)\b", value):
            return "I"
        if value.strip() == "void":
            return ""
        if re.search(r"\b(?:u?int32_t)\b", value):
            return "i"
        raise ValueError(f"unclassified WASM C type: {value}")

    for name, result, args in re.findall(
        r"GIII_IMPORT\((\w+)\)\s+(\w+)\s+\w+\(([^)]*)\);", _strip_comments(header.read_text())
    ):
        try:
            c_imports[name] = (
                "(" + "".join(c_type(a) for a in args.split(",")) + ")" + c_type(result)
            )
        except ValueError as exc:
            errors.append(str(exc))
    rust_imports = {}
    for name, args, result in re.findall(
        r"pub fn (\w+)\(([^)]*)\)(?: -> (\w+))?;", rust.read_text()
    ):
        signature = ""
        for arg in args.split(",") if args else []:
            if not arg.strip():
                continue
            if ":" not in arg:
                errors.append(f"unclassified WASM Rust argument: {arg}")
                continue
            kind = arg.split(":", 1)[1].strip()
            signature += (
                "i"
                if "*" in kind or kind in ("i32", "u32")
                else "I"
                if kind in ("i64", "u64")
                else "?"
            )
        rust_imports[name] = (
            "("
            + signature
            + ")"
            + {"": "", "i32": "i", "u32": "i", "i64": "I", "u64": "I"}.get(result, "?")
        )
    for label, imports in (("C", c_imports), ("Rust", rust_imports)):
        for name in sorted(set(native) | set(imports)):
            if native.get(name) != imports.get(name):
                errors.append(
                    f"WASM {label} binding {name}: {imports.get(name)} "
                    f"!= runtime {native.get(name)}"
                )
    symbols = {
        f"wasm:{name}": {"kind": "wasm-import", "decl": signature, "header": "giii_wasm.h"}
        for name, signature in sorted(native.items())
    }
    return symbols, errors


def current_api(root: Path) -> tuple[dict[str, Any], list[str]]:
    include = root / "sdk" / "include"
    symbols: dict[str, dict[str, str]] = {}
    errors: list[str] = []
    headers = sorted(p.relative_to(include).as_posix() for p in include.rglob("*.h"))
    for h in headers:
        syms, errs = parse_header((include / h).read_text(encoding="utf-8"))
        for name, info in syms.items():
            info["header"] = h
            symbols[name] = info
        errors += [f"{h}: {e}" for e in errs]
    native_header = root / "sdk/native/include/giii_native.h"
    if native_header.is_file():
        native_symbols, native_errors = parse_header(native_header.read_text())
        for name, info in native_symbols.items():
            info["header"] = "giii_native.h"
            symbols[f"native:{name}"] = info
        errors.extend(native_errors)
    wasm_header = root / "sdk/wasm/include/giii_wasm.h"
    if wasm_header.is_file():
        declaration_text = wasm_header.read_text().split("/* --- helpers")[0]
        declaration_text = re.sub(r"GIII_IMPORT\(\w+\)\s*", "", declaration_text)
        declarations, declaration_errors = parse_header(declaration_text)
        for name, info in declarations.items():
            info["header"] = "giii_wasm.h"
            symbols[f"wasm-header:{name}"] = info
        errors.extend(declaration_errors)
    wasm_symbols, wasm_errors = wasm_api(root)
    symbols.update(wasm_symbols)
    feature_path = root / "sdk/abi/features.json"
    if feature_path.is_file():
        for name, feature in json.loads(feature_path.read_text())["features"].items():
            symbols[f"feature:{name}"] = {
                "kind": "feature-revision",
                "decl": f"{feature['maturity']}@{feature['revision']}",
                "header": "features.json",
            }
    errors.extend(wasm_errors)
    version = tuple(int(symbols.get(m, {}).get("decl", "-1")) for m in VERSION_MACROS)
    api = {
        "sdk_version": ".".join(map(str, version)),
        "headers": headers,
        "symbols": {k: symbols[k] for k in sorted(symbols) if k not in VERSION_MACROS},
    }
    return api, errors


def diff(base: dict[str, Any], cur: dict[str, Any]) -> dict[str, list[str]]:
    b, c = base["symbols"], cur["symbols"]
    return {
        "removed": sorted(set(b) - set(c)),
        "changed": sorted(k for k in set(b) & set(c) if b[k]["decl"] != c[k]["decl"]),
        "added": sorted(set(c) - set(b)),
    }


def _version(s: str) -> tuple[int, ...]:
    return tuple(int(x) for x in s.split("."))


def required_bump_ok(base_v: str, cur_v: str, breaking: bool, changed_any: bool) -> str | None:
    b, c = _version(base_v), _version(cur_v)
    if not changed_any:
        return None
    if c <= b:
        return f"SDK version {cur_v} must be greater than baseline {base_v}"
    if breaking:
        if b[0] == 0 and (c[0] > 0 or c[1] > b[1]):
            return None
        if c[0] > b[0]:
            return None
        return (
            f"breaking change needs a major bump (or a minor bump while 0.x): {base_v} -> {cur_v}"
        )
    return None


def baseline_path(root: Path) -> Path:
    return root / "sdk" / "abi" / "public_api.json"


def check(root: Path | None = None, base_ref: str | None = None) -> Report:
    root = root or repo_root()
    r = Report("abi")
    feature_path = root / "sdk/abi/features.json"
    if feature_path.is_file():
        registry = json.loads(feature_path.read_text())
        expected = "/* Public feature revisions. Kept in sync with features.json by ABI CI. */\n"
        for name, feature in registry["features"].items():
            if feature["maturity"] not in ("Experimental", "Stable") or feature["revision"] < 1:
                r.error(f"invalid maturity/revision for {name}")
            expected += (
                f'GIII_FEATURE_REVISION("{name}", "{feature["maturity"]}", {feature["revision"]})\n'
            )
        if (root / "sdk/abi/feature_revisions.inc").read_text() != expected:
            r.error("feature_revisions.inc does not match features.json")
    cur, errors = current_api(root)
    for e in errors:
        r.error(e)
    path = baseline_path(root)
    if not path.is_file():
        r.error(f"{path.relative_to(root)} missing; run `giii abi update`")
        return r
    base = json.loads(path.read_text())
    if base_ref:
        previous_text = git(root, "show", f"{base_ref}:sdk/abi/public_api.json")
        if previous_text is None:
            r.error(f"cannot read ABI baseline from {base_ref}")
        else:
            previous = json.loads(previous_text)
            previous_diff = diff(previous, cur)
            problem = required_bump_ok(
                previous["sdk_version"],
                cur["sdk_version"],
                bool(previous_diff["removed"] or previous_diff["changed"]),
                any(previous_diff.values()),
            )
            if problem:
                r.error(f"base-ref compatibility: {problem}")
    d = diff(base, cur)
    for k in d["removed"]:
        r.error(f"BREAKING: {k} removed from the public API")
    for k in d["changed"]:
        r.error(
            f"BREAKING: {k} changed\n    was: {base['symbols'][k]['decl']}\n    now: "
            f"{cur['symbols'][k]['decl']}"
        )
    for k in d["added"]:
        r.error(f"{k} added but the baseline was not updated")
    if base["sdk_version"] != cur["sdk_version"] and not any(d.values()):
        r.error(
            f"SDK version changed {base['sdk_version']} -> {cur['sdk_version']} "
            "without updating the baseline"
        )
    if not r.errors:
        r.note(
            f"public API matches baseline (SDK {cur['sdk_version']}, {len(cur['symbols'])} symbols)"
        )
    else:
        r.note("if intentional: bump GIII_SDK_VERSION_* and run `giii abi update`")
    return r


def update(root: Path | None = None) -> Report:
    root = root or repo_root()
    r = Report("abi-update")
    cur, errors = current_api(root)
    for e in errors:
        r.error(e)
    path = baseline_path(root)
    if path.is_file():
        base = json.loads(path.read_text())
        d = diff(base, cur)
        breaking = bool(d["removed"] or d["changed"])
        problem = required_bump_ok(
            base["sdk_version"], cur["sdk_version"], breaking, any(d.values())
        )
        if problem:
            r.error(problem)
        for k, v in d.items():
            if v:
                r.note(f"{k}: {', '.join(v)}")
    if r.ok:
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(json.dumps(cur, indent=2, ensure_ascii=False) + "\n")
        r.note(f"wrote {path.relative_to(root)}")
    return r
