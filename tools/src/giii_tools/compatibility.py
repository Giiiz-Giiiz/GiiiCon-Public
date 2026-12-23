"""SDK maturity/revision compatibility shared by lint and pre-install checks."""

from __future__ import annotations

import json
import re
from pathlib import Path

from .abi import current_api
from .common import Report, repo_root


def check_manifest(
    manifest: dict,
    root: Path | None = None,
    sdk_version: str | None = None,
    features: dict | None = None,
) -> Report:
    root = root or repo_root()
    report = Report("compatibility")
    sdk_version = sdk_version or current_api(root)[0]["sdk_version"]
    features = (
        features
        if features is not None
        else json.loads((root / "sdk/abi/features.json").read_text())["features"]
    )
    sdk = manifest.get("sdk", {})

    def version(value: str) -> tuple[int, ...]:
        if not re.fullmatch(r"(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)", value):
            raise ValueError(f"unsupported SDK version {value!r}")
        return tuple(map(int, value.split(".")))

    try:
        required, available = version(sdk["min"]), version(sdk_version)
        if required[0] != available[0] or required > available:
            report.error(f"needs SDK {sdk['min']}, target OS has {sdk_version}")
        if "exact" in sdk and sdk["exact"] != sdk_version:
            report.error(
                f"needs exact Experimental SDK {sdk['exact']}, target OS has {sdk_version}"
            )
        if "exact" in sdk:
            version(sdk["exact"])
    except (KeyError, TypeError, ValueError) as exc:
        report.error(f"invalid SDK requirement: {exc}")
    seen = set()
    for requirement in sdk.get("features", []):
        match = re.fullmatch(r"([a-z][a-z0-9_.]*)@([1-9][0-9]{0,4})", requirement)
        if not match:
            report.error(f"invalid SDK feature revision {requirement!r}")
            continue
        name, revision = match.group(1), int(match.group(2))
        if name in seen:
            report.error(f"duplicate SDK feature {name}")
        seen.add(name)
        supported = features.get(name)
        if supported is None:
            report.error(f"SDK feature {name} is unavailable on target OS")
        elif revision != supported["revision"]:
            report.error(
                f"needs {name}@{revision}; target provides {name}@{supported['revision']} "
                f"({supported['maturity']})"
            )
        else:
            report.note(f"{requirement}: {supported['maturity']}, compatible")
    if report.ok:
        report.note(f"SDK requirements compatible with target {sdk_version}")
    return report
