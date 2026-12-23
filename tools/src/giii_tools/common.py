"""Shared helpers: repository paths, lockfile access and error reporting."""

from __future__ import annotations

import json
import os
import subprocess
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any


def repo_root() -> Path:
    env = os.environ.get("GIII_REPO_ROOT")
    if env:
        return Path(env).resolve()
    here = Path(__file__).resolve()
    for parent in here.parents:
        if (parent / "toolchain.lock.json").is_file():
            return parent
    raise RuntimeError("toolchain.lock.json not found; set GIII_REPO_ROOT")


def load_json(path: Path) -> Any:
    with path.open(encoding="utf-8") as f:
        return json.load(f)


def load_lock(root: Path | None = None) -> dict[str, Any]:
    return load_json((root or repo_root()) / "toolchain.lock.json")


def git(root: Path, *args: str) -> str | None:
    try:
        out = subprocess.run(["git", *args], cwd=root, check=True, capture_output=True, text=True)
    except (OSError, subprocess.CalledProcessError):
        return None
    return out.stdout.strip()


@dataclass
class Report:
    """Collects findings so a check reports every problem, not just the first."""

    name: str
    errors: list[str] = field(default_factory=list)
    warnings: list[str] = field(default_factory=list)
    notes: list[str] = field(default_factory=list)

    def error(self, msg: str) -> None:
        self.errors.append(msg)

    def warn(self, msg: str) -> None:
        self.warnings.append(msg)

    def note(self, msg: str) -> None:
        self.notes.append(msg)

    @property
    def ok(self) -> bool:
        return not self.errors

    def print(self) -> int:
        for n in self.notes:
            print(f"[{self.name}] {n}")
        for w in self.warnings:
            print(f"[{self.name}] WARNING: {w}")
        for e in self.errors:
            print(f"[{self.name}] ERROR: {e}")
        status = "OK" if self.ok else f"FAILED ({len(self.errors)} error(s))"
        print(f"[{self.name}] {status}")
        return 0 if self.ok else 1
