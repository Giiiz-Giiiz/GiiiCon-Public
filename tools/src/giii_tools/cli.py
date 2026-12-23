"""Command line entry point: `giii <command>` (run via `uv run --project tools giii`)."""

from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path

from . import (
    abi,
    budget,
    devtool,
    font,
    fw,
    hardware,
    index,
    measure,
    native,
    ostool,
    package,
    pins,
    profile,
    profiles,
    sbom,
    schema,
    shots,
    sim,
    testreport,
    theme,
    usbcli,
)
from .common import repo_root


def _cmd_pins(a: argparse.Namespace) -> int:
    return pins.run(check_env=a.check_env).print()


def _cmd_abi(a: argparse.Namespace) -> int:
    return (abi.update() if a.action == "update" else abi.check(base_ref=a.base_ref)).print()


def _cmd_schema(a: argparse.Namespace) -> int:
    return schema.check([Path(p).resolve() for p in a.files]).print()


def _cmd_budget(a: argparse.Namespace) -> int:
    r, summary = budget.check(
        Path(a.build_dir).resolve(), a.profile, Path(a.size_json).resolve() if a.size_json else None
    )
    if a.json:
        print(json.dumps(summary, indent=2))
    return r.print()


def _cmd_profiles(a: argparse.Namespace) -> int:
    return profiles.check(Path(a.sdkconfig), a.profile).print()


def _cmd_sbom(a: argparse.Namespace) -> int:
    return sbom.write(Path(a.build_dir).resolve(), Path(a.out).resolve()).print()


def _cmd_fw(a: argparse.Namespace) -> int:
    if a.action == "build":
        rc = 0
        for p in a.profile or fw.PROFILES:
            rc |= fw.build(p, clean=a.clean).print()
        return rc
    if a.action == "qemu":
        out, log = fw.qemu(a.profile[0] if a.profile else "hardware-test", a.seconds)
        run = measure.write_run(
            out,
            Path("measurements") / f"qemu-{measure.default_run_id()}",
            {"notes": "QEMU, UART console overlay"},
            "qemu",
        )
        print(out)
        print(f"log: {log}")
        print(json.dumps(run, indent=2, ensure_ascii=False))
        # QEMU does not model every peripheral; those results are expected to fail there.
        unexpected = [f for f in run["results"]["failed"] if f not in a.qemu_allow_fail]
        complete = run["build"] is not None and all(run["suites"].values())
        ok = complete and not unexpected and not run["parse_problems"]
        print(f"qemu verdict: {'pass' if ok else 'fail'} (allowed: {a.qemu_allow_fail})")
        return 0 if ok else 1
    if a.action == "package":
        root = repo_root()
        return fw.package(root, a.profile[0], fw.build_dir_for(root, a.profile[0])).print()
    return fw.compare(Path(a.a), Path(a.b)).print()


def _cmd_measure(a: argparse.Namespace) -> int:
    run_id = a.run_id or measure.default_run_id()
    out = Path(a.out) / run_id
    conditions = {
        "board_serial": a.board_serial,
        "lcd_revision": a.lcd_revision,
        "power": a.power,
        "notes": a.notes,
        "covers": a.covers or [],
    }
    if a.action == "parse":
        raw = Path(a.log).read_text(errors="replace")
    else:
        raw = measure.capture_serial(a.port, a.baud, a.duration, a.until_suite_end)
    summary = measure.write_run(raw, out, conditions, a.environment)
    print(json.dumps(summary, indent=2, ensure_ascii=False))
    print(f"run written to {out}")
    return 0 if summary["verdict"] == "pass" else 1


def _cmd_tests(a: argparse.Namespace) -> int:
    junit = []
    for spec in a.junit or []:
        env, _, path = spec.partition("=")
        junit.append((env, Path(path)))
    text, ok = testreport.build(junit, Path(a.hardware_runs) if a.hardware_runs else None)
    if a.out:
        Path(a.out).write_text(text)
    print(text)
    return 0 if ok else 1


def _cmd_pack(a: argparse.Namespace) -> int:
    return package.pack_dir(Path(a.src), Path(a.out), Path(a.key) if a.key else None).print()


def _cmd_verify(a: argparse.Namespace) -> int:
    return max(package.verify_file(Path(f)).print() for f in a.files)


def _cmd_font(a: argparse.Namespace) -> int:
    return font.convert([Path(p) for p in a.bdf], Path(a.out), a.subset).print()


def _cmd_native(a: argparse.Namespace) -> int:
    return native.symbols(a.check).print()


def _cmd_shots(a: argparse.Namespace) -> int:
    done = shots.convert(Path(a.src), Path(a.out))
    print(f"{len(done)} screenshots -> {a.out}")
    return 0 if done else 1


def _cmd_os(a: argparse.Namespace) -> int:
    if a.action == "pack":
        return ostool.pack_artifacts(
            Path(a.path), Path(a.out), Path(a.key) if a.key else None
        ).print()
    if a.action == "verify":
        return ostool.verify_file(Path(a.path), a.pub).print()
    if a.action == "devkey":
        return ostool.devkey(a.check).print()
    return ostool.release(a.profile, Path(a.out), Path(a.key) if a.key else None).print()


def _cmd_profile(a: argparse.Namespace) -> int:
    if a.action == "lint":
        return max(profile.lint(Path(p)).print() for p in a.paths)
    return profile.pack(
        Path(a.paths[0]),
        Path(a.out or "profile.giii"),
        a.id,
        a.name,
        Path(a.key) if a.key else None,
    ).print()


def _cmd_hw(a: argparse.Namespace) -> int:
    return max(
        hardware.lint(Path(d), hardware_test=a.hardware_test, drivers=a.driver).print()
        for d in a.paths
    )


def _cmd_theme(a: argparse.Namespace) -> int:
    if a.action == "lint":
        return max(theme.lint(Path(d)).print() for d in a.dirs)
    return theme.preview(Path(a.dirs[0]), Path(a.out or "theme-preview")).print()


def _cmd_keygen(a: argparse.Namespace) -> int:
    print(package.keygen(Path(a.out)))
    return 0


def _cmd_index(a: argparse.Namespace) -> int:
    lib = Path(a.library)
    arts = Path(a.artifacts) if a.artifacts else None
    if a.action == "check":
        return index.check(lib, arts, a.online).print()
    if a.action == "keygen":
        index.Keys.generate(Path(a.keys), a.roots)
        print(f"keys in {a.keys} (keep root keys offline)")
        return 0
    if a.action == "init":
        return index.init(Path(a.keys), Path(a.site), a.now, a.threshold).print()
    if a.action == "rotate":
        return index.rotate(
            Path(a.keys), Path(a.new_keys), Path(a.site), a.now, a.threshold
        ).print()
    if a.action == "build":
        return index.build(lib, Path(a.keys), Path(a.site), arts, a.online, a.now).print()
    return index.verify(
        Path(a.site), Path(a.root or Path(a.site) / "root" / "1.gix"), a.now
    ).print()


def build_parser() -> argparse.ArgumentParser:
    p = argparse.ArgumentParser(prog="giii", description=__doc__)
    sub = p.add_subparsers(dest="command", required=True)

    s = sub.add_parser("pins", help="verify that every dependency is pinned and recorded")
    s.add_argument("--check-env", action="store_true", help="also verify $IDF_PATH")
    s.set_defaults(func=_cmd_pins)

    s = sub.add_parser("abi", help="public SDK API/ABI baseline")
    s.add_argument("action", choices=["check", "update"])
    s.add_argument("--base-ref", help="compare public API against a git revision")
    s.set_defaults(func=_cmd_abi)

    s = sub.add_parser("schema", help="validate package manifests")
    s.add_argument("files", nargs="*", help="additional manifests that must be valid")
    s.set_defaults(func=_cmd_schema)

    s = sub.add_parser("budget", help="check Flash/RAM budgets of a firmware build")
    s.add_argument("--build-dir", required=True)
    s.add_argument("--profile", required=True, choices=fw.PROFILES)
    s.add_argument("--size-json")
    s.add_argument("--json", action="store_true")
    s.set_defaults(func=_cmd_budget)

    s = sub.add_parser("profiles", help="policy check of a generated sdkconfig")
    s.add_argument("--sdkconfig", required=True)
    s.add_argument("--profile", required=True, choices=fw.PROFILES)
    s.set_defaults(func=_cmd_profiles)

    s = sub.add_parser("sbom", help="SPDX SBOM + third-party notices for a firmware build")
    s.add_argument("--build-dir", required=True)
    s.add_argument("--out", required=True)
    s.set_defaults(func=_cmd_sbom)

    s = sub.add_parser("fw", help="build / package / compare firmware")
    s.add_argument("action", choices=["build", "package", "compare", "qemu"])
    s.add_argument("--seconds", type=float, default=8.0, help="qemu: how long to run")
    s.add_argument(
        "--qemu-allow-fail",
        action="append",
        default=[
            "psram.present",
            "board.identified",
            "display.boot_screen",
            "input.touch",
            "audio.i2s",
            "time.rtc_valid",
            "sensor.imu",
        ],
        help="qemu: results QEMU cannot satisfy (default: PSRAM and the board's I2C devices)",
    )
    s.add_argument("--profile", action="append", choices=fw.PROFILES)
    s.add_argument("--clean", action="store_true", help="delete the build directory first")
    s.add_argument("a", nargs="?", help="compare: first giii-build.json")
    s.add_argument("b", nargs="?", help="compare: second giii-build.json")
    s.set_defaults(func=_cmd_fw)

    s = sub.add_parser("measure", help="hardware measurement runs")
    s.add_argument("action", choices=["parse", "capture"])
    s.add_argument("--log", help="parse: raw serial log file")
    s.add_argument("--port", help="capture: serial port, e.g. /dev/ttyACM0")
    s.add_argument("--baud", type=int, default=115200)
    s.add_argument("--duration", type=float, default=60.0)
    s.add_argument("--until-suite-end", default="boot")
    s.add_argument("--out", default="measurements")
    s.add_argument("--run-id")
    s.add_argument("--board-serial", default="")
    s.add_argument("--lcd-revision", default="")
    s.add_argument("--power", default="", help="e.g. usb-5v / battery-3.9v")
    s.add_argument("--notes", default="")
    s.add_argument("--covers", action="append", help="hardware registry test id(s)")
    s.add_argument(
        "--environment",
        choices=measure.ENVIRONMENTS,
        default="hardware",
        help="where the log came from; only `hardware` runs count as hardware results",
    )
    s.set_defaults(func=_cmd_measure)

    s = sub.add_parser("pack", help="build a .giii package from a directory with manifest.json")
    s.add_argument("src")
    s.add_argument("--out", required=True)
    s.add_argument("--key", help="Ed25519 private key (PEM); omit for an unsigned local package")
    s.set_defaults(func=_cmd_pack)

    s = sub.add_parser("verify", help="verify .giii packages")
    s.add_argument("files", nargs="+")
    s.set_defaults(func=_cmd_verify)

    s = sub.add_parser("font", help="convert BDF bitmap fonts to the device format (GFT1)")
    s.add_argument("--bdf", action="append", required=True, help="first font wins per glyph")
    s.add_argument("--subset", choices=sorted(font.SUBSETS), default="jis1")
    s.add_argument("--out", required=True)
    s.set_defaults(func=_cmd_font)

    s = sub.add_parser("native", help="native app ABI (#11)")
    nsub = s.add_subparsers(dest="native_cmd", required=True)
    n = nsub.add_parser("symbols", help="regenerate the symbol-list hashes header")
    n.add_argument("--check", action="store_true", help="fail if the header is out of date")
    n.set_defaults(func=_cmd_native)

    s = sub.add_parser("shots", help="host-test screenshots (BMP) to PNG for the docs")
    s.add_argument("--src", default="build/host/shell-shots")
    s.add_argument("--out", default="docs/os/shell")
    s.set_defaults(func=_cmd_shots)

    s = sub.add_parser("os", help="signed OS images, the development OS key, release sets (#28)")
    s.add_argument("action", choices=["pack", "verify", "devkey", "release"])
    s.add_argument("path", nargs="?", help="pack: build artifacts dir; verify: .gos file")
    s.add_argument("--out", help="pack: .gos file; release: output directory")
    s.add_argument("--key", help="OS signing key (Ed25519 PEM); default: the development key")
    s.add_argument("--pub", help="verify: public key (64 hex); default: the development key")
    s.add_argument("--check", action="store_true", help="devkey: fail if the header is stale")
    s.add_argument(
        "--profile", choices=["development", "hardware-test", "release"], default="release"
    )
    s.set_defaults(func=_cmd_os)

    s = sub.add_parser("profile", help="settings profiles: lint and pack (#24)")
    s.add_argument("action", choices=["lint", "pack"])
    s.add_argument("paths", nargs="+", help="profile directories or profile.json files")
    s.add_argument("--out", help="pack: the .giii to write")
    s.add_argument("--id", help="pack from a profile.json: the package id")
    s.add_argument("--name", help="pack from a profile.json: the name people see")
    s.add_argument("--key", help="publisher key (Ed25519 PEM); omit for an unsigned package")
    s.set_defaults(func=_cmd_profile)

    s = sub.add_parser("hw", help="check hardware profiles (hardware.json) on the PC (#26)")
    s.add_argument("action", choices=["lint"])
    s.add_argument("paths", nargs="+", help="profile package directories or hardware.json files")
    s.add_argument("--hardware-test", action="store_true", help="as the hardware-test build")
    s.add_argument("--driver", action="append", help="a driver package that is installed")
    s.set_defaults(func=_cmd_hw)

    s = sub.add_parser("theme", help="check and preview themes on the PC (#23)")
    s.add_argument("action", choices=["lint", "preview"])
    s.add_argument("dirs", nargs="+", help="theme package directories")
    s.add_argument("--out", help="preview: output directory for PNG screens")
    s.set_defaults(func=_cmd_theme)

    s = sub.add_parser("keygen", help="create an Ed25519 publisher key")
    s.add_argument("--out", required=True)
    s.set_defaults(func=_cmd_keygen)

    s = sub.add_parser("index", help="official library: check PRs, build / verify the signed index")
    s.add_argument("action", choices=["check", "keygen", "init", "rotate", "build", "verify"])
    s.add_argument("--library", default="library")
    s.add_argument("--artifacts", help="directory of <sha256>.giii (instead of downloading)")
    s.add_argument("--online", action="store_true", help="download external release assets")
    s.add_argument("--keys", default="index-keys", help="directory of role keys (*.pem)")
    s.add_argument("--new-keys", help="rotate: the next root's keys")
    s.add_argument("--roots", type=int, default=1, help="keygen: number of root keys")
    s.add_argument("--threshold", type=int, default=1, help="root signature threshold")
    s.add_argument("--site", default="build/index-site")
    s.add_argument("--root", help="verify: trusted root (default: site/root/1.gix)")
    s.add_argument("--now", type=int, help="pretend time (epoch seconds), for tests")
    s.set_defaults(func=_cmd_index)

    devtool.add_parser(sub)
    sim.add_parser(sub)
    usbcli.add_parser(sub)

    s = sub.add_parser("tests", help="combined test report")
    s.add_argument("action", choices=["report"])
    s.add_argument("--junit", action="append", help="ENV=path/to/junit.xml (ENV: host, ...)")
    s.add_argument("--hardware-runs", help="directory of `giii measure` runs")
    s.add_argument("--out")
    s.set_defaults(func=_cmd_tests)
    return p


def main(argv: list[str] | None = None) -> int:
    args = build_parser().parse_args(argv)
    if args.command == "measure" and args.action == "parse" and not args.log:
        print("--log is required for parse", file=sys.stderr)
        return 2
    if args.command == "measure" and args.action == "capture" and not args.port:
        print("--port is required for capture", file=sys.stderr)
        return 2
    return args.func(args)


if __name__ == "__main__":
    sys.exit(main())
