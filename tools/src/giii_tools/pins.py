"""`giii pins`: every dependency that reaches a build must be pinned and recorded.

Checks
  * toolchain.lock.json itself (ESP-IDF tag + commit, container digest)
  * the devcontainer and CI use exactly that container image digest
  * GitHub Actions are referenced by full commit SHA, and pull_request
    workflows are read-only and cannot reach secrets (signing keys)
  * idf_component.yml dependencies use exact versions that match the lock
  * firmware/dependencies.lock agrees with the lock
  * forbidden dependencies (e.g. Arduino) are absent
  * optionally, the active ESP-IDF checkout ($IDF_PATH) is the pinned one
"""

from __future__ import annotations

import os
import re
from pathlib import Path
from typing import Any

import yaml

from .common import Report, git, load_lock, repo_root

SHA40 = re.compile(r"^[0-9a-f]{40}$")
DIGEST = re.compile(r"^sha256:[0-9a-f]{64}$")
EXACT_VERSION = re.compile(r"^\d+\.\d+\.\d+(~\d+)?$")
IDF_TAG = re.compile(r"^v(\d+\.\d+\.\d+)$")
USES = re.compile(r"^\s*-?\s*uses:\s*([^\s#]+)", re.MULTILINE)
SOURCE_DIRS = ("firmware", "components", "sdk", "examples")
SKIP_DIRS = {"build", "managed_components", ".git", "node_modules", ".venv"}


def _source_files(root: Path, patterns: tuple[str, ...]) -> list[Path]:
    out: list[Path] = []
    for d in SOURCE_DIRS:
        base = root / d
        if not base.is_dir():
            continue
        for pattern in patterns:
            for p in base.rglob(pattern):
                if not SKIP_DIRS.intersection(p.relative_to(root).parts):
                    out.append(p)
    return sorted(out)


def container_ref(lock: dict[str, Any]) -> str:
    c = lock["container"]
    return f"{c['image']}:{c['tag']}@{c['digest']}"


def check_lock(lock: dict[str, Any], r: Report) -> str | None:
    idf = lock.get("esp_idf", {})
    m = IDF_TAG.match(idf.get("version", ""))
    if not m:
        r.error(f"esp_idf.version must be an exact tag like v5.5.4, got {idf.get('version')!r}")
    if not SHA40.match(idf.get("commit", "")):
        r.error("esp_idf.commit must be a full 40-character commit SHA")
    c = lock.get("container", {})
    if c.get("tag") != idf.get("version"):
        r.error(
            f"container tag {c.get('tag')!r} differs from esp_idf.version {idf.get('version')!r}"
        )
    if not DIGEST.match(c.get("digest", "")):
        r.error("container.digest must be a sha256 digest")
    return m.group(1) if m else None


def check_container_refs(root: Path, lock: dict[str, Any], r: Report) -> None:
    expected = container_ref(lock)
    image_short = lock["container"]["image"].removeprefix("docker.io/")
    dockerfile = root / ".devcontainer" / "Dockerfile"
    if not dockerfile.is_file():
        r.error(".devcontainer/Dockerfile is missing")
    else:
        froms = [
            ln.split()[1]
            for ln in dockerfile.read_text().splitlines()
            if ln.strip().upper().startswith("FROM ")
        ]
        if expected not in froms:
            r.error(f".devcontainer/Dockerfile must use FROM {expected} (found {froms})")
    for wf in sorted((root / ".github" / "workflows").glob("*.y*ml")):
        text = wf.read_text()
        for ref in re.findall(r"(?:docker\.io/)?" + re.escape(image_short) + r"[^\s'\"]*", text):
            if not ref.startswith("docker.io/"):
                ref = "docker.io/" + ref
            if ref != expected:
                r.error(f"{wf.relative_to(root)} uses {ref}, expected {expected}")


def check_actions(root: Path, r: Report) -> None:
    for wf in sorted((root / ".github" / "workflows").glob("*.y*ml")):
        for ref in USES.findall(wf.read_text()):
            if ref.startswith("./") or ref.startswith("docker://"):
                continue
            _, _, version = ref.partition("@")
            if not SHA40.match(version):
                r.error(f"{wf.relative_to(root)}: action {ref} must be pinned to a full commit SHA")


def check_component_manifests(
    root: Path, lock: dict[str, Any], idf_version: str | None, r: Report
) -> None:
    managed = lock.get("components", {}).get("managed", {})
    for manifest in _source_files(root, ("idf_component.yml",)):
        rel = manifest.relative_to(root)
        data = yaml.safe_load(manifest.read_text()) or {}
        for name, spec in (data.get("dependencies") or {}).items():
            version = spec.get("version") if isinstance(spec, dict) else spec
            version = str(version) if version is not None else ""
            if name == "idf":
                if idf_version and version != idf_version:
                    r.error(f"{rel}: idf must be exactly {idf_version!r}, got {version!r}")
                continue
            if isinstance(spec, dict) and ("path" in spec or "git" in spec):
                r.error(
                    f"{rel}: {name} uses a path/git source; vendor it or pin it via the registry"
                )
                continue
            if not EXACT_VERSION.match(version):
                r.error(f"{rel}: {name} version {version!r} is not an exact pin")
            elif name not in managed:
                r.error(f"{rel}: {name} is not recorded in toolchain.lock.json components.managed")
            elif managed[name].get("version") != version:
                r.error(f"{rel}: {name} {version} differs from lock {managed[name].get('version')}")


def check_dependencies_lock(
    root: Path, lock: dict[str, Any], idf_version: str | None, r: Report
) -> None:
    path = root / "firmware" / "dependencies.lock"
    if not path.is_file():
        r.error("firmware/dependencies.lock is missing; build once and commit it")
        return
    data = yaml.safe_load(path.read_text()) or {}
    managed = lock.get("components", {}).get("managed", {})
    for name, info in (data.get("dependencies") or {}).items():
        version = str(info.get("version", ""))
        if name == "idf":
            if idf_version and version != idf_version:
                r.error(f"dependencies.lock resolved idf {version}, lock says {idf_version}")
            continue
        if name not in managed:
            r.error(f"dependencies.lock contains {name} {version}, not recorded in the lock")
        elif managed[name].get("version") != version:
            r.error(
                f"dependencies.lock has {name} {version}, lock says {managed[name].get('version')}"
            )
    if data.get("target") not in (None, lock["board"]["target"]):
        r.error(f"dependencies.lock target {data.get('target')} != {lock['board']['target']}")


INCLUDE = re.compile(r'^\s*#\s*include\s*[<"]([^>"]+)[>"]', re.MULTILINE)
REQUIRES = re.compile(r"(?:PRIV_)?REQUIRES\s+([^)]*)", re.MULTILINE)


def check_forbidden(root: Path, lock: dict[str, Any], r: Report) -> None:
    items = lock.get("forbidden", {}).get("items", [])
    if not items:
        return
    names: list[tuple[Path, str]] = []
    for manifest in _source_files(root, ("idf_component.yml",)):
        data = yaml.safe_load(manifest.read_text()) or {}
        names += [(manifest, n) for n in (data.get("dependencies") or {})]
    for cm in _source_files(root, ("CMakeLists.txt",)):
        for group in REQUIRES.findall(cm.read_text()):
            names += [(cm, n) for n in group.split() if n.isidentifier()]
    includes: list[tuple[Path, str]] = []
    for src in _source_files(root, ("*.c", "*.cpp", "*.h", "*.hpp", "*.ino")):
        if src.suffix == ".ino":
            r.error(f"{src.relative_to(root)}: Arduino sketch files are not allowed")
        includes += [(src, inc) for inc in INCLUDE.findall(src.read_text(errors="replace"))]
    for item in items:
        pat = item["pattern"].lower()
        for path, name in names + includes:
            if pat in name.lower():
                r.error(
                    f"{path.relative_to(root)}: forbidden dependency {name!r} ({item['reason']})"
                )


def check_python_lock(root: Path, r: Report) -> None:
    if not (root / "tools" / "uv.lock").is_file():
        r.error("tools/uv.lock is missing (run `uv lock` in tools/)")


def _idf_version_from_tree(idf_path: Path) -> str | None:
    cmake = idf_path / "tools" / "cmake" / "version.cmake"
    if not cmake.is_file():
        return None
    parts = dict(re.findall(r"set\(IDF_VERSION_(MAJOR|MINOR|PATCH)\s+(\d+)\)", cmake.read_text()))
    if len(parts) != 3:
        return None
    return f"v{parts['MAJOR']}.{parts['MINOR']}.{parts['PATCH']}"


def check_active_idf(lock: dict[str, Any], r: Report) -> None:
    idf_path = os.environ.get("IDF_PATH")
    if not idf_path:
        r.error("--check-env given but IDF_PATH is not set")
        return
    p = Path(idf_path)
    head = git(p, "rev-parse", "HEAD")
    if head:
        if head != lock["esp_idf"]["commit"]:
            r.error(f"IDF_PATH is at {head}, lock pins {lock['esp_idf']['commit']}")
        else:
            r.note(f"IDF_PATH commit matches {lock['esp_idf']['version']}")
        return
    version = _idf_version_from_tree(p)
    if version != lock["esp_idf"]["version"]:
        r.error(f"IDF_PATH reports {version}, lock pins {lock['esp_idf']['version']}")
    else:
        r.note(f"IDF_PATH version matches {version} (no git metadata to compare the commit)")


def run(check_env: bool = False, root: Path | None = None) -> Report:
    root = root or repo_root()
    r = Report("pins")
    lock = load_lock(root)
    idf_version = check_lock(lock, r)
    check_container_refs(root, lock, r)
    check_actions(root, r)
    check_workflow_secrets(root, r)
    check_component_manifests(root, lock, idf_version, r)
    check_dependencies_lock(root, lock, idf_version, r)
    check_forbidden(root, lock, r)
    check_python_lock(root, r)
    check_vendored(root, lock, r)
    if check_env:
        check_active_idf(lock, r)
    return r


def _triggers(doc: dict[Any, Any]) -> set[str]:
    on = doc.get("on", doc.get(True))  # PyYAML parses a bare `on:` key as True
    if isinstance(on, str):
        return {on}
    if isinstance(on, list):
        return set(on)
    return set(on or {})


def check_workflow_secrets(root: Path, r: Report) -> None:
    """Jobs that run for pull requests must never see signing keys or other secrets."""
    for wf in sorted((root / ".github" / "workflows").glob("*.y*ml")):
        rel = wf.relative_to(root)
        text = wf.read_text()
        doc = yaml.safe_load(text) or {}
        triggers = _triggers(doc)
        if "pull_request_target" in triggers:
            r.error(f"{rel}: pull_request_target runs untrusted code with secrets; not allowed")
        if "pull_request" not in triggers:
            continue
        for ref in re.findall(r"secrets\.(\w+)", text):
            if ref != "GITHUB_TOKEN":
                r.error(f"{rel}: runs on pull_request but references secrets.{ref}")
        perms = doc.get("permissions")
        if not isinstance(perms, dict) or any(v == "write" for v in perms.values()):
            r.error(f"{rel}: pull_request workflows need explicit read-only `permissions:`")
        for name, job in (doc.get("jobs") or {}).items():
            jp = job.get("permissions") if isinstance(job, dict) else None
            if isinstance(jp, dict) and any(v == "write" for v in jp.values()):
                r.error(f"{rel}: job {name} requests write permissions on pull_request")


def check_vendored(root: Path, lock: dict[str, Any], r: Report) -> None:
    """Vendored sources must match the lock and their recorded per-file hashes."""
    import hashlib
    import json

    recorded = {k: v for k, v in lock.get("vendored", {}).items() if not k.startswith("$")}
    base = root / "third_party"
    present = {p.parent.name: p for p in base.glob("*/VENDOR.json")} if base.is_dir() else {}
    for name in sorted(set(recorded) | set(present)):
        if name not in present:
            r.error(f"vendored {name} is in the lock but third_party/{name}/VENDOR.json is missing")
            continue
        if name not in recorded:
            r.error(f"third_party/{name} is not recorded in toolchain.lock.json vendored")
            continue
        doc = json.loads(present[name].read_text())
        if doc.get("commit") != recorded[name].get("commit") or not SHA40.match(
            doc.get("commit", "")
        ):
            r.error(f"third_party/{name}: commit differs from the lock or is not a full SHA")
        vdir = present[name].parent
        listed = set(doc.get("files", {}))
        actual = {
            str(p.relative_to(vdir))
            for p in vdir.rglob("*")
            if p.is_file() and p.name != "VENDOR.json"
        }
        for extra in sorted(actual - listed):
            r.error(f"third_party/{name}/{extra} is not listed in VENDOR.json")
        for rel, digest in sorted(doc.get("files", {}).items()):
            f = vdir / rel
            if not f.is_file():
                r.error(f"third_party/{name}/{rel} is missing")
            elif hashlib.sha256(f.read_bytes()).hexdigest() != digest:
                r.error(f"third_party/{name}/{rel} was modified (hash mismatch); re-vendor instead")
