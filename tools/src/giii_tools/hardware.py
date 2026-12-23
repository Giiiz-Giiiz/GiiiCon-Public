"""`giii hw lint`: check hardware profiles (hardware.json, #26) on the PC.

    giii hw lint examples/hardware/ports-input
    giii hw lint my/hardware.json --hardware-test --driver dev.me.sensor

The JSON schema (sdk/schema/hardware.schema.json) catches typos; the device's own checks
(components/giii_bus: ports, reserved pins, logic levels, address clashes, the 5 V budget)
run through build/host/giii_hw_check against the CoreS3 Lite connectors, so a profile that
passes here is not refused by the device for those reasons.
"""

from __future__ import annotations

import subprocess
from pathlib import Path

from .common import Report, load_json, repo_root
from .schema import errors_for, validator

SCHEMA = Path("sdk/schema/hardware.schema.json")


def lint(
    path: Path,
    root: Path | None = None,
    hardware_test: bool = False,
    drivers: list[str] | None = None,
) -> Report:
    root = root or repo_root()
    hj = path / "hardware.json" if path.is_dir() else path
    r = Report(f"hardware {path.name}")
    if not hj.is_file():
        r.error(f"{hj} is missing")
        return r
    for e in errors_for(validator(root, SCHEMA), hj):
        r.error(f"hardware.json {e}")
    mf = hj.parent / "manifest.json"
    if path.is_dir() and mf.is_file():
        m = load_json(mf)
        if m.get("type") != "profile":
            r.error("manifest.json: a hardware profile is a package of type profile")
        deps = {d.get("id") for d in m.get("dependencies", [])}
        for port in load_json(hj).get("ports", {}).values():
            for dev in port.get("devices", []):
                drv = dev.get("driver")
                if drv and drv not in deps:
                    r.warn(f"driver {drv} is not a dependency: the device refuses it if missing")
    exe = root / "build" / "host" / "giii_hw_check"
    if not exe.is_file():
        r.warn("build/host/giii_hw_check not built: the device's checks did not run")
        return r
    cmd = [str(exe), str(hj)]
    if hardware_test:
        cmd.append("--hardware-test")
    for d in drivers or []:
        cmd += ["--driver", d]
    p = subprocess.run(cmd, capture_output=True, text=True)
    for line in p.stdout.splitlines():
        if line.startswith("error: "):
            r.error(line[7:])
        elif line.startswith("ok: "):
            r.note(line[4:])
    if p.returncode != 0 and not r.errors:
        r.error(f"giii_hw_check failed ({p.returncode})")
    return r
