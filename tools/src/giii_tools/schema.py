"""`giii schema`: validate package manifests and input profiles against sdk/schema.

Every manifest under examples/ and tests/fixtures/manifests/valid must pass;
every file under tests/fixtures/manifests/invalid must be rejected, so the
schema cannot silently become permissive. Input profiles under
tests/fixtures/input follow the same rule by name: invalid-* must be rejected,
everything else (including semantic-*, which only the C importer can refuse)
must pass.
"""

from __future__ import annotations

from pathlib import Path

from jsonschema import Draft202012Validator

from .common import Report, load_json, repo_root

SCHEMA = Path("sdk/schema/package-manifest.schema.json")
INPUT_SCHEMA = Path("sdk/schema/input-profile.schema.json")


def validator(root: Path, schema_path: Path = SCHEMA) -> Draft202012Validator:
    schema = load_json(root / schema_path)
    Draft202012Validator.check_schema(schema)
    return Draft202012Validator(schema)


def errors_for(v: Draft202012Validator, path: Path) -> list[str]:
    data = load_json(path)
    return [
        f"{'/'.join(map(str, e.absolute_path)) or '<root>'}: {e.message}"
        for e in sorted(v.iter_errors(data), key=lambda e: list(e.absolute_path))
    ]


def check(extra: list[Path] | None = None, root: Path | None = None) -> Report:
    root = root or repo_root()
    r = Report("schema")
    v = validator(root)
    must_pass = sorted((root / "examples").rglob("manifest.json"))
    must_pass += sorted((root / "tests/fixtures/manifests/valid").glob("*.json"))
    must_pass += list(extra or [])
    must_fail = sorted((root / "tests/fixtures/manifests/invalid").glob("*.json"))
    for p in must_pass:
        errs = errors_for(v, p)
        rel = p.relative_to(root) if p.is_relative_to(root) else p
        if errs:
            r.error(f"{rel}: " + "; ".join(errs))
        else:
            r.note(f"valid: {rel}")
    for p in must_fail:
        if not errors_for(v, p):
            r.error(f"{p.relative_to(root)} is expected to be rejected but passed")
        else:
            r.note(f"rejected as expected: {p.relative_to(root)}")
    iv = validator(root, INPUT_SCHEMA)
    for p in sorted((root / "tests/fixtures/input").glob("*.json")):
        errs = errors_for(iv, p)
        rel = p.relative_to(root)
        if p.name.startswith("invalid-"):
            if not errs:
                r.error(f"{rel} is expected to be rejected but passed")
            else:
                r.note(f"rejected as expected: {rel}")
        elif errs:
            r.error(f"{rel}: " + "; ".join(errs))
        else:
            r.note(f"valid: {rel}")
    return r
