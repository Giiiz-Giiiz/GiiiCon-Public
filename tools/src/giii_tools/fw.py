"""`giii fw`: build firmware profiles and package traceable artifacts.

`giii fw build --profile <p>` runs idf.py with the profile's sdkconfig defaults,
then produces build/fw-<p>/artifacts/ containing the binaries, the resolved
sdkconfig, size report, SBOM, notices and giii-build.json, which ties the
artifact to its commit, profile, board, ESP-IDF commit and dependency locks.

Requires an exported ESP-IDF environment (IDF_PATH, IDF_PYTHON_ENV_PATH).
"""

from __future__ import annotations

import hashlib
import json
import os
import shutil
import subprocess
from pathlib import Path
from typing import Any

from . import budget, profiles, sbom
from .common import Report, git, load_json, load_lock, repo_root

PROFILES = ("development", "hardware-test", "release")
ARTIFACT_FILES = (
    "bootloader/bootloader.bin",
    "partition_table/partition-table.bin",
    "ota_data_initial.bin",
    "flash_args",
    "flasher_args.json",
    "sdkconfig",
    "size.json",
)


def idf_python() -> list[str]:
    env = os.environ.get("IDF_PYTHON_ENV_PATH")
    if not env or not os.environ.get("IDF_PATH"):
        raise SystemExit("ESP-IDF environment not exported (source $IDF_PATH/export.sh)")
    return [str(Path(env) / "bin" / "python")]


def build_dir_for(root: Path, profile: str) -> Path:
    return root / "build" / f"fw-{profile}"


def run_idf_build(
    root: Path, profile: str, build_dir: Path, clean: bool, overlays: tuple[str, ...] = ()
) -> None:
    fw = root / "firmware"
    if clean and build_dir.exists():
        shutil.rmtree(build_dir)
    parts = [fw / "sdkconfig.defaults", fw / "profiles" / f"{profile}.defaults"]
    parts += [fw / "profiles" / "overlays" / f"{o}.defaults" for o in overlays]
    defaults = ";".join(str(p) for p in parts)
    # The resolved sdkconfig must always come from the committed defaults; ESP-IDF
    # does not re-apply changed defaults to an existing sdkconfig.
    for stale in (build_dir / "sdkconfig", build_dir / "sdkconfig.old"):
        stale.unlink(missing_ok=True)
    cmd = idf_python() + [
        str(Path(os.environ["IDF_PATH"]) / "tools" / "idf.py"),
        "-C",
        str(fw),
        "-B",
        str(build_dir),
        f"-DSDKCONFIG={build_dir / 'sdkconfig'}",
        f"-DSDKCONFIG_DEFAULTS={defaults}",
        "build",
    ]
    subprocess.run(cmd, check=True)
    desc = load_json(build_dir / "project_description.json")
    with (build_dir / "size.json").open("w") as out:
        subprocess.run(
            idf_python()
            + [
                "-m",
                "esp_idf_size",
                "--ng",  # json2 exists only in the NG mode; some installs default to legacy
                "--format",
                "json2",
                str(build_dir / f"{desc['project_name']}.map"),
            ],
            check=True,
            stdout=out,
        )


def sha256(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def manifest(root: Path, profile: str, build_dir: Path, budget_summary: dict[str, Any]) -> dict:
    lock = load_lock(root)
    desc = load_json(build_dir / "project_description.json")
    idf_path = Path(desc["idf_path"])
    files = [desc["app_bin"], *ARTIFACT_FILES]
    status = git(root, "status", "--porcelain", "--untracked-files=no")
    return {
        "schema": 1,
        "git": {"sha": git(root, "rev-parse", "HEAD"), "dirty": bool(status)},
        "profile": profile,
        "board": lock["board"],
        "esp_idf": {
            "version": desc.get("git_revision"),
            "commit": git(idf_path, "rev-parse", "HEAD"),
            "pinned": lock["esp_idf"],
        },
        "compiler": desc.get("c_compiler"),
        "toolchain_lock_sha256": sha256(root / "toolchain.lock.json"),
        "dependencies_lock_sha256": sha256(root / "firmware" / "dependencies.lock"),
        "sdkconfig_sha256": sha256(build_dir / "sdkconfig"),
        "artifacts": {
            f: {"sha256": sha256(build_dir / f), "bytes": (build_dir / f).stat().st_size}
            for f in files
            if (build_dir / f).is_file()
        },
        "budget": budget_summary,
    }


def package(root: Path, profile: str, build_dir: Path) -> Report:
    r = Report(f"fw:{profile}")
    pr = profiles.check(build_dir / "sdkconfig", profile)
    br, summary = budget.check(build_dir, profile)
    out = build_dir / "artifacts"
    if out.exists():
        shutil.rmtree(out)
    sr = sbom.write(build_dir, out, root)
    for sub in (pr, br, sr):
        sub.print()
        r.errors += sub.errors
    desc = load_json(build_dir / "project_description.json")
    for f in (desc["app_bin"], *ARTIFACT_FILES):
        src = build_dir / f
        if src.is_file():
            # Keep the build-relative layout so `esptool write_flash @flash_args` works here.
            (out / f).parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(src, out / f)
    shutil.copy2(root / "toolchain.lock.json", out)
    shutil.copy2(root / "firmware" / "dependencies.lock", out)
    m = manifest(root, profile, build_dir, summary)
    embedded = (build_dir / desc["app_bin"]).read_bytes()
    if m["git"]["sha"] and m["git"]["sha"].encode() not in embedded:
        r.error(f"app binary does not embed the current commit {m['git']['sha']}; stale build info")
    if profile.encode() not in embedded:
        r.error(f"app binary does not embed the profile name {profile!r}")
    (out / "giii-build.json").write_text(json.dumps(m, indent=2) + "\n")
    r.note(
        f"artifacts in {out.relative_to(root)} (app sha256 "
        f"{m['artifacts'][desc['app_bin']]['sha256'][:16]}…)"
    )
    return r


def build(profile: str, clean: bool = False, root: Path | None = None) -> Report:
    root = root or repo_root()
    bdir = build_dir_for(root, profile)
    run_idf_build(root, profile, bdir, clean)
    return package(root, profile, bdir)


def compare(a: Path, b: Path) -> Report:
    """Compares two giii-build.json files artifact by artifact."""
    r = Report("repro")
    ma, mb = load_json(a), load_json(b)
    for key in ("git", "profile", "sdkconfig_sha256", "toolchain_lock_sha256"):
        if ma.get(key) != mb.get(key):
            r.error(f"inputs differ in {key}: {ma.get(key)} vs {mb.get(key)}")
    for name, info in ma["artifacts"].items():
        other = mb["artifacts"].get(name)
        if name == "size.json":
            continue  # contains absolute paths of the build directory
        if other is None:
            r.error(f"{name} missing from second build")
        elif other["sha256"] != info["sha256"]:
            r.error(f"{name} differs: {info['sha256']} vs {other['sha256']}")
        else:
            r.note(f"{name} identical ({info['sha256'][:16]}…)")
    return r


def qemu(profile: str, seconds: float, root: Path | None = None) -> tuple[str, Path]:
    """Builds a UART-console variant and boots it in ESP-IDF's QEMU. Not hardware."""
    root = root or repo_root()
    bdir = root / "build" / f"qemu-{profile}"
    run_idf_build(root, profile, bdir, clean=False, overlays=("qemu",))
    image = bdir / "flash.bin"
    subprocess.run(
        idf_python()
        + [
            "-m",
            "esptool",
            "--chip",
            "esp32s3",
            "merge_bin",
            "--fill-flash-size",
            "16MB",
            "-o",
            str(image),
            "@flash_args",
        ],
        cwd=bdir,
        check=True,
        stdout=subprocess.DEVNULL,
    )
    qemu_bin = shutil.which("qemu-system-xtensa")
    if qemu_bin is None:
        raise SystemExit("qemu-system-xtensa not found (idf_tools.py install qemu-xtensa)")
    cmd = [
        qemu_bin,
        "-nographic",
        "-machine",
        "esp32s3",
        "-m",
        "8M",
        "-drive",
        f"file={image},if=mtd,format=raw",
    ]
    try:
        out = subprocess.run(
            cmd, capture_output=True, text=True, timeout=seconds, errors="replace"
        ).stdout
    except subprocess.TimeoutExpired as e:
        raw = e.stdout or b""
        out = raw.decode("utf-8", "replace") if isinstance(raw, bytes) else raw
    log = bdir / "qemu.log"
    log.write_text(out)
    return out, log
