"""Rebuild native template sources for PC; never run an Xtensa ELF on the host."""

from __future__ import annotations

import os
import subprocess
import tempfile
from pathlib import Path

from .common import repo_root


def run(args, directory: Path) -> int:
    root = repo_root()
    source = directory / "src/app.c"
    if not source.is_file():
        print("sim: native requires project sources (src/app.c); a device ELF cannot run on PC")
        return 2
    if args.memory is not None or args.fault_frame != 1000000000 or args.profile or args.seed != 1:
        print("sim: native source backend does not provide VM budget/fault/profile/seed controls")
        return 2
    for name in ("storage", "replay", "camera", "sensors", "mic"):
        if getattr(args, name, None):
            print(f"sim: native source backend does not provide --{name}")
            return 2
    with tempfile.TemporaryDirectory(prefix="giii-native-sim-") as temp:
        executable = Path(temp) / "app"
        command = [
            os.environ.get("CC", "cc"),
            "-std=c11",
            "-DGIII_NATIVE_HOST",
            "-I",
            str(root / "sdk/native/include"),
            str(source),
            str(root / "sdk/src/native_host.c"),
            "-o",
            str(executable),
        ]
        try:
            subprocess.run(command, check=True)
            command = [
                str(executable),
                "--frames",
                str(args.frames),
                "--step-us",
                str(args.step_us),
            ]
            for name in ("screen", "audio"):
                if getattr(args, name, None):
                    command += ["--" + name, str(Path(getattr(args, name)).resolve())]
            return subprocess.run(command, check=False, timeout=10).returncode
        except (OSError, subprocess.CalledProcessError, subprocess.TimeoutExpired) as exc:
            print(f"sim: native source rebuild failed: {exc}")
            return 2
