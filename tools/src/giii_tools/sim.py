"""Execute device Lua/WASM artifacts with the deterministic PC backend."""

from __future__ import annotations

import json
import struct
import subprocess
import tempfile
from pathlib import Path

from .common import repo_root
from .package import check_path, parse


def bundle(directory: Path) -> bytes:
    files = sorted(directory.rglob("*.lua"))
    if not files or len(files) > 64:
        raise ValueError("Lua bundle needs 1..64 files")
    data = bytearray(b"GLB1" + struct.pack("<H", len(files)))
    for path in files:
        name = path.relative_to(directory).as_posix().encode("ascii")
        if not path.resolve().is_relative_to(directory.resolve()):
            raise ValueError("Lua module escapes the package")
        source = path.read_bytes()
        if len(name) > 255:
            raise ValueError("Lua module path too long")
        data += bytes([len(name)]) + name + struct.pack("<I", len(source)) + source
    return bytes(data)


def run(args) -> int:
    try:
        with tempfile.TemporaryDirectory(prefix="giii-sim-") as temp:
            original = Path(args.project).resolve()
            directory = original
            if original.is_dir() and (original / "manifest.json").is_file():
                project_manifest = json.loads((original / "manifest.json").read_text())
                if (
                    isinstance(project_manifest, dict)
                    and project_manifest.get("runtime") == "native-elf"
                ):
                    from . import native_sim

                    return native_sim.run(args, original)
            if original.is_file():
                package = parse(original.read_bytes())
                directory = Path(temp) / "pkg"
                directory.mkdir()
                for name, data in package.entries.items():
                    check_path(name)
                    target = directory / name
                    target.parent.mkdir(parents=True, exist_ok=True)
                    target.write_bytes(data)
                manifest = package.manifest
            else:
                if (directory / "dist/pkg/manifest.json").is_file():
                    directory /= "dist/pkg"
                manifest = json.loads((directory / "manifest.json").read_text())
            if not isinstance(manifest, dict):
                raise ValueError("manifest must be an object")
            runtime = manifest.get("runtime")
            if runtime not in ("lua", "wasm"):
                print(
                    f"sim: {runtime or manifest.get('type')} requires its dedicated "
                    "theme preview/profile lint/hw lint or native host rebuild"
                )
                return 2
            executable = (
                Path(args.simulator).resolve()
                if args.simulator
                else repo_root() / "build/host/giii_sim"
            )
            if not executable.is_file():
                print(
                    "sim: build the backend: cmake -S . -B build/host -G Ninja && "
                    "cmake --build build/host --target giii_sim"
                )
                return 2
            entry = manifest.get("entry", "main.lua" if runtime == "lua" else "main.wasm")
            check_path(entry)
            artifact = directory / entry
            if not artifact.is_file() or not artifact.resolve().is_relative_to(directory.resolve()):
                raise ValueError("entry is missing or escapes the package")
            storage = (
                Path(args.storage).resolve()
                if args.storage
                else (
                    original.parent / ("." + original.stem + "-sim")
                    if original.is_file()
                    else original / ".giii-sim"
                )
            )
            storage.mkdir(parents=True, exist_ok=True)
            if runtime == "lua":
                artifact = Path(temp) / "app.glb"
                artifact.write_bytes(bundle(directory))
            resources = manifest.get("resources", {})
            if not isinstance(resources, dict):
                raise ValueError("resources must be an object")
            memory = (
                args.memory if args.memory is not None else resources.get("memory_request", 8 << 20)
            )
            permission_names = (
                "camera",
                "microphone",
                "network",
                "bluetooth",
                "external_bus",
                "background",
                "shared_files",
                "hid_output",
                "experimental",
                "native",
            )
            requested = manifest.get("permissions", [])
            if not isinstance(requested, list) or any(
                name not in permission_names for name in requested
            ):
                raise ValueError("invalid permissions")
            permissions = sum(1 << permission_names.index(name) for name in set(requested))
            command = [
                str(executable),
                runtime,
                str(artifact),
                "--entry",
                entry,
                "--frames",
                str(args.frames),
                "--step-us",
                str(args.step_us),
                "--seed",
                str(args.seed),
                "--storage",
                str(storage),
                "--app-id",
                str(manifest.get("id", "dev.giii.sim")),
                "--permissions",
                str(permissions),
                "--memory",
                str(memory),
                "--fault-frame",
                str(args.fault_frame),
                "--profile",
                str(int(args.profile)),
            ]
            for name in ("screen", "replay", "audio", "camera", "sensors", "mic"):
                value = getattr(args, name)
                if value:
                    command += ["--" + name, str(Path(value).resolve())]
            return subprocess.run(command, check=False).returncode
    except (OSError, ValueError, TypeError, KeyError) as error:
        print(f"sim: {error}")
        return 2


def add_parser(sub) -> None:
    parser = sub.add_parser("sim", help="run Lua/WASM artifacts on PC (not device performance)")
    parser.add_argument("project", nargs="?", default=".")
    parser.add_argument("--simulator", help="path to giii_sim")
    parser.add_argument("--frames", type=int, default=60)
    parser.add_argument("--step-us", type=int, default=16667)
    parser.add_argument("--seed", type=int, default=1)
    parser.add_argument("--memory", type=int, help="app memory budget in bytes")
    parser.add_argument(
        "--fault-frame", type=int, default=1000000000, help="inject runtime failure at frame"
    )
    parser.add_argument(
        "--profile", action="store_true", help="print runtime events and memory peak"
    )
    for name in ("screen", "storage", "replay", "audio", "camera", "sensors", "mic"):
        parser.add_argument("--" + name)
    parser.set_defaults(func=run)
