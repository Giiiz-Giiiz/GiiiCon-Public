"""External SDK project creation, artifact builds, and device command shortcuts."""

from __future__ import annotations

import argparse
import json
import os
import re
import shutil
import subprocess
import tempfile
from pathlib import Path

from . import package, profile, theme, usbcli
from .common import Report, repo_root
from .schema import validator

TEMPLATES = ("lua", "wasm-c", "wasm-rust", "native", "theme", "profile", "widget", "i2c-driver")


def new(path: Path, template: str, package_id: str | None = None) -> Report:
    r = Report("new")
    name = path.name.lower()
    manifest_id = package_id or f"dev.example.{name}"
    if not re.fullmatch(r"[a-z][a-z0-9-]*(\.[a-z0-9][a-z0-9-]*){2,}", manifest_id):
        r.error("invalid package id; use --id dev.example.my-app")
        return r
    if path.exists():
        r.error(f"{path} already exists; refusing to overwrite")
        return r
    shutil.copytree(repo_root() / "sdk/templates" / template, path)
    manifest = json.loads((path / "manifest.json").read_text())
    manifest["id"] = manifest_id
    manifest["name"] = {"en": path.name[:64]}
    (path / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")
    cargo = path / "Cargo.toml"
    if cargo.exists():
        sdk = (repo_root() / "sdk/rust/giii").as_posix()
        cargo.write_text(cargo.read_text().replace("@SDK_RUST@", sdk))
    (path / "README.md").write_text(
        f"# {path.name}\n\n"
        "giii lint .\ngiii build .\ngiii sim dist/pkg\n"
        "giii sign dist/*.giii --key publisher.pem --out signed.giii\n"
        "giii install signed.giii --port /dev/ttyACM0\n"
        f"giii run {manifest_id} --port /dev/ttyACM0\n"
        "giii logs --port /dev/ttyACM0\n\n"
        "PC simulation does not guarantee device performance. Native needs the ESP32-S3 "
        "toolchain and device Native Trust; declarative packages use theme/profile preview.\n"
    )
    r.note(f"created {template} project: {path}")
    return r


ICON_MAX = 96  # GIII_MANIFEST_ICON_MAX


def check_icon(data: bytes) -> str | None:
    """Why the device would refuse this Home tile image, or None."""
    if len(data) < 54 or data[:2] != b"BM":
        return "not a BMP image"
    header, width, height = (
        int.from_bytes(data[o : o + 4], "little", signed=True) for o in (14, 18, 22)
    )
    bpp = int.from_bytes(data[28:30], "little")
    compression = int.from_bytes(data[30:34], "little")
    if header < 40 or not (
        (bpp == 24 and compression == 0) or (bpp in (16, 32) and compression in (0, 3))
    ):
        return f"unsupported BMP ({bpp} bits, compression {compression}); use uncompressed 24-bit"
    if not (1 <= width <= ICON_MAX and 1 <= abs(height) <= ICON_MAX):
        return f"{width}x{abs(height)} is over {ICON_MAX}x{ICON_MAX}"
    return None


def lint(path: Path) -> Report:
    r = Report("lint")
    try:
        if path.is_file():
            return package.verify_file(path)
        manifest = json.loads((path / "manifest.json").read_text())
        for err in validator(repo_root()).iter_errors(manifest):
            r.error(f"manifest: {err.message}")
        runtime = manifest.get("runtime")
        config = path / "giii-project.json"
        template = json.loads(config.read_text()).get("template") if config.exists() else None
        entry = manifest.get("entry")
        source = {"wasm-c": "main.c", "wasm-rust": "src/lib.rs", "native": "src/app.c"}.get(
            template, entry
        )
        if source:
            package.check_path(source)
            if not (path / source).is_file():
                r.error(f"missing source/entry: {source}")
        # Source projects may depend on published SDK headers/crates, not OS internals.
        for suffix in ("*.c", "*.h", "*.rs"):
            for code in path.rglob(suffix):
                if "dist" in code.relative_to(path).parts:
                    continue
                text = code.read_text()
                if re.search(r'(?:components|firmware|third_party)/|giii/[^"<>]+', text):
                    r.error(f"{code.relative_to(path)}: use public SDK imports only")
                if re.search(r"\bgiii_(?:sup|hal|platform|runtime|pkgmgr)_", text):
                    r.error(f"{code.relative_to(path)}: nonpublic OS symbol dependency")
        description = manifest.get("description")
        for lang, text in description.items() if isinstance(description, dict) else ():
            if isinstance(text, str) and len(text.encode()) > 240:
                r.error(f"description.{lang}: {len(text.encode())} bytes; the device keeps 240")
        icon = manifest.get("icon")
        if isinstance(icon, str):
            package.check_path(icon)
            if not (path / icon).is_file():
                r.error(f"missing icon: {icon}")
            elif why := check_icon((path / icon).read_bytes()):
                r.error(f"icon {icon}: {why}")
        if runtime == "lua" and source and (path / source).is_file():
            if (path / source).read_bytes().startswith(b"\x1bLua"):
                r.error("Lua bytecode is not accepted; distribute source")
        if manifest.get("type") == "theme":
            check = theme.lint(path)
            r.errors.extend(check.errors)
        if manifest.get("type") == "profile":
            check = profile.lint(path)
            r.errors.extend(check.errors)
    except (OSError, ValueError, KeyError) as e:
        r.error(str(e))
    return r


def _command(args: list[str], cwd: Path) -> None:
    subprocess.run(args, cwd=cwd, check=True)


def build(path: Path, out: Path | None = None, compiler: str | None = None) -> Report:
    r = lint(path)
    r.name = "build"
    if not r.ok:
        return r
    path = path.resolve()
    try:
        manifest = json.loads((path / "manifest.json").read_text())
        config = path / "giii-project.json"
        kind = json.loads(config.read_text()).get("template") if config.exists() else None
        dist = path / "dist"
        dist.mkdir(exist_ok=True)
        with tempfile.TemporaryDirectory(prefix=".stage-", dir=dist) as temp:
            stage = Path(temp)
            shutil.copyfile(path / "manifest.json", stage / "manifest.json")
            # Build only deployable content; never bundle Cargo targets, keys or sources.
            for filename in (
                "theme.json",
                "profile.json",
                "contributes.json",
                "hardware.json",
                "settings.json",
            ):
                if (path / filename).is_file():
                    shutil.copyfile(path / filename, stage / filename)
            for dirname in ("assets", "fonts", "images", "sounds"):
                if (path / dirname).is_dir():
                    shutil.copytree(path / dirname, stage / dirname)
            icon = manifest.get("icon")
            if icon and not (stage / icon).is_file():
                (stage / icon).parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(path / icon, stage / icon)
            entry = manifest.get("entry")
            if entry:
                package.check_path(entry)
                dest = stage / entry
                dest.parent.mkdir(parents=True, exist_ok=True)
                if kind == "wasm-c":
                    cc = compiler or os.environ.get("GIII_WASM_CC", "clang")
                    _command(
                        [
                            cc,
                            "--target=wasm32",
                            "-O2",
                            "-nostdlib",
                            "-mno-bulk-memory",
                            "-Wl,--no-entry",
                            "-Wl,--export=giii_start",
                            "-Wl,--export=giii_event",
                            "-Wl,--export-memory",
                            "-Wl,-z,stack-size=8192",
                            "-Wl,--max-memory=262144",
                            "-I",
                            str(repo_root() / "sdk/wasm/include"),
                            *(
                                ["-B", os.environ["GIII_WASM_LD_DIR"]]
                                if "GIII_WASM_LD_DIR" in os.environ
                                else []
                            ),
                            str(path / "main.c"),
                            "-o",
                            str(dest),
                        ],
                        path,
                    )
                elif kind == "wasm-rust":
                    _command(
                        [
                            "cargo",
                            "build",
                            "--offline",
                            "--release",
                            "--target",
                            "wasm32-unknown-unknown",
                            "--target-dir",
                            str(dist / "cargo"),
                        ],
                        path,
                    )
                    shutil.copyfile(
                        dist / "cargo/wasm32-unknown-unknown/release/giii_app.wasm", dest
                    )
                elif kind == "native":
                    _command(
                        [
                            compiler or "xtensa-esp32s3-elf-gcc",
                            "-Os",
                            "-mlongcalls",
                            "-fPIC",
                            "-ffunction-sections",
                            "-fdata-sections",
                            "-fvisibility=hidden",
                            "-shared",
                            "-nostdlib",
                            "-nostartfiles",
                            "-e",
                            "giii_native_main",
                            "-Wl,--gc-sections",
                            "-I",
                            str(repo_root() / "sdk/native/include"),
                            str(path / "src/app.c"),
                            "-lgcc",
                            "-o",
                            str(dest),
                        ],
                        path,
                    )
                elif manifest.get("runtime") == "lua":
                    for source in path.rglob("*.lua"):
                        if "dist" not in source.relative_to(path).parts:
                            target = stage / source.relative_to(path)
                            target.parent.mkdir(parents=True, exist_ok=True)
                            shutil.copyfile(source, target)
                else:
                    shutil.copyfile(path / entry, dest)
            target = out or dist / f"{path.name}.giii"
            target = target.resolve()
            target.parent.mkdir(parents=True, exist_ok=True)
            packed = package.pack_dir(stage, target, None)
            r.errors.extend(packed.errors)
            r.notes.extend(packed.notes)
            if packed.ok:
                # Publish complete stage after successful compilation/packing.
                previous = dist / "pkg"
                if previous.exists():
                    shutil.rmtree(previous)
                shutil.copytree(stage, previous)
    except (OSError, ValueError, subprocess.CalledProcessError) as e:
        r.error(f"{e}; install the requested compiler separately (no automatic downloads)")
    return r


def sign(src: Path, out: Path, key: Path) -> Report:
    r = Report("sign")
    try:
        parsed = package.parse(src.read_bytes())
        errors = list(validator(repo_root()).iter_errors(parsed.manifest))
        if errors:
            raise ValueError("; ".join(e.message for e in errors))
        out.write_bytes(
            package.build(
                parsed.manifest,
                [package.Entry(n, b) for n, b in parsed.entries.items()],
                package.load_key(key),
            )
        )
        r.note(f"signed {out}")
    except Exception as e:  # report malformed packages and invalid keys without traceback
        r.error(str(e))
    return r


def _run(a: argparse.Namespace) -> int:
    if a.command == "new":
        return new(Path(a.path), a.template, a.id).print()
    if a.command == "build":
        return build(Path(a.path), Path(a.out) if a.out else None, a.compiler).print()
    if a.command == "lint":
        return max(lint(Path(p)).print() for p in a.paths)
    return sign(Path(a.path), Path(a.out), Path(a.key)).print()


def add_parser(sub: argparse._SubParsersAction) -> None:
    s = sub.add_parser("new", help="create a standalone SDK project")
    s.add_argument("path")
    s.add_argument("--template", choices=TEMPLATES, default="lua")
    s.add_argument("--id")
    s.set_defaults(func=_run)
    s = sub.add_parser("build", help="compile and package an SDK project into dist/")
    s.add_argument("path", nargs="?", default=".")
    s.add_argument("--out")
    s.add_argument("--compiler", help="WASM clang or ESP32-S3 C compiler")
    s.set_defaults(func=_run)
    s = sub.add_parser("lint", help="validate SDK projects or package files")
    s.add_argument("paths", nargs="+")
    s.set_defaults(func=_run)
    s = sub.add_parser("sign", help="sign an existing artifact with an Ed25519 publisher key")
    s.add_argument("path")
    s.add_argument("--key", required=True)
    s.add_argument("--out", required=True)
    s.set_defaults(func=_run)
    for action in ("install", "run", "logs"):
        s = sub.add_parser(action, help=f"USB {action} (same pairing and device approval rules)")
        s.add_argument("args", nargs="*")
        s.add_argument("--port")
        s.add_argument("--sim", help="USB protocol simulator command")
        s.add_argument("--dev", action="store_true")
        s.add_argument("--minutes", type=int, default=30)
        s.add_argument("--native", action="store_true")
        s.add_argument("--replace", action="store_true")
        s.add_argument("--console", action="store_true")
        s.set_defaults(func=usbcli._checked, action=action)
