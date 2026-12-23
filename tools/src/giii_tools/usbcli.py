"""`giii usb`: the PC companion's command line (#20).

    giii usb --port /dev/ttyACM0 info
    giii usb --port COM5 install my-app.giii
    giii usb --sim "build/host/giii_usb_sim" list

Every command pairs first: the device asks its owner to allow this PC.
Changes and data exports are confirmed on the device unless a developer
session (`--dev`) was approved there.
"""

from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path

from . import compatibility, package
from .usbproto import Client, DeviceError, open_transport


def _log(e: dict) -> None:
    print(f"[{e.get('lvl', '?')}] {e.get('tag', '')}: {e.get('msg', '')}", file=sys.stderr)


def _client(a: argparse.Namespace) -> Client:
    c = Client(
        open_transport(a.port, a.sim),
        on_log=_log,
        on_pending=lambda m: print(f"... {m}", file=sys.stderr),
        on_noise=(lambda b: sys.stderr.write(b.decode("utf-8", "replace"))) if a.console else None,
    )
    c.connect()
    if a.dev or a.action == "logs":
        c.dev(minutes=a.minutes, native=a.native)
    return c


def run(a: argparse.Namespace) -> int:
    if a.action == "gui":
        from . import usbgui

        return usbgui.main(a.port, a.sim)
    try:
        c = _client(a)
    except (DeviceError, TimeoutError, OSError) as e:
        print(f"connect: {e}", file=sys.stderr)
        return 1
    try:
        return _do(c, a)
    except (DeviceError, TimeoutError, OSError) as e:
        print(f"{a.action}: {e}", file=sys.stderr)
        return 1
    finally:
        c.bye()
        c.transport.close()


def _do(c: Client, a: argparse.Namespace) -> int:
    if a.action == "info":
        print(json.dumps(c.info(), indent=2))
    elif a.action == "list":
        for p in c.packages():
            print(f"{p['id']:40} {p['version']:10} {p['type']:8} {p['origin']:8} {p['key']}")
    elif a.action == "install":
        info = c.info()
        encoded_sdk = info.get("sdk")
        target_sdk = (
            f"{encoded_sdk >> 16}.{(encoded_sdk >> 8) & 255}.{encoded_sdk & 255}"
            if isinstance(encoded_sdk, int)
            else None
        )
        target_features = {
            name: {"revision": revision, "maturity": "Experimental"}
            for name, revision in info.get("sdk_feature_revisions", {}).items()
        }
        for f in a.args:
            blob = Path(f).read_bytes()
            try:
                manifest = package.parse(blob).manifest
            except ValueError as exc:
                print(f"install: {exc}", file=sys.stderr)
                return 1
            if target_sdk is not None:
                preflight = compatibility.check_manifest(
                    manifest, sdk_version=target_sdk, features=target_features
                )
                if not preflight.ok:
                    return preflight.print()
            elif manifest.get("sdk", {}).get("features") or "exact" in manifest.get("sdk", {}):
                print(
                    "install: target does not report SDK compatibility information", file=sys.stderr
                )
                return 1

            def bar(done: int, total: int, name: str = f) -> None:
                print(f"\r{name}: {done * 100 // total:3d}%", end="", file=sys.stderr)

            r = c.install(blob, replace=a.replace, progress=bar)
            print(file=sys.stderr)
            print(f"{'updated' if r['updated'] else 'installed'} {r['id']} {r['version']}")
    elif a.action == "os-update":
        blob = Path(a.args[0]).read_bytes()

        def obar(done: int, total: int) -> None:
            print(f"\rOS: {done * 100 // total:3d}%", end="", file=sys.stderr)

        c.os_update(blob, progress=obar)
        print(file=sys.stderr)
        print(
            "OS written and verified; the device restarts into it and commits it after "
            "its health check"
        )
    elif a.action == "settings-export":
        Path(a.args[0]).write_text(
            json.dumps(c.settings_export(), indent=2, ensure_ascii=False) + "\n"
        )
        print(f"saved {a.args[0]} (make it a profile: giii profile pack)")
    elif a.action == "os-key":
        c.os_key(a.args[0], revoke=a.revoke)
        print(("revoked" if a.revoke else "trusted") + " OS key " + a.args[0][:16])
    elif a.action == "uninstall":
        for pkg in a.args:
            c.uninstall(pkg, keep_data=a.keep_data)
            print(f"removed {pkg}")
    elif a.action == "run":
        c.run(a.args[0])
    elif a.action == "logs":
        c.logs(True)
        print("streaming logs (Ctrl+C to stop)", file=sys.stderr)
        try:
            while True:
                c.pump(0.5)
        except KeyboardInterrupt:
            c.logs(False)
    elif a.action == "backup":
        Path(a.args[1]).write_bytes(c.backup(a.args[0]))
        print(f"saved {a.args[1]}")
    elif a.action == "restore":
        r = c.restore(a.args[0], Path(a.args[1]).read_bytes(), replace=a.replace)
        print(f"restored {r['entries']} files")
    return 0


ARGS = {
    "info": 0,
    "list": 0,
    "install": -1,
    "uninstall": -1,
    "run": 1,
    "logs": 0,
    "backup": 2,
    "restore": 2,
    "gui": 0,
    "os-update": 1,
    "os-key": 1,
    "settings-export": 1,
}


def add_parser(sub: argparse._SubParsersAction) -> None:
    s = sub.add_parser("usb", help="PC companion: install / manage packages over USB")
    s.add_argument("action", choices=sorted(ARGS))
    s.add_argument("args", nargs="*", help="files or package ids (backup/restore: ID FILE)")
    s.add_argument("--port", help="serial port of the device (COM5, /dev/ttyACM0, ...)")
    s.add_argument("--sim", help="talk to a simulator command instead (stdin/stdout)")
    s.add_argument("--dev", action="store_true", help="open a developer session first")
    s.add_argument("--minutes", type=int, default=30)
    s.add_argument("--native", action="store_true", help="developer session may add native code")
    s.add_argument("--replace", action="store_true", help="owner agreed to a publisher change")
    s.add_argument("--keep-data", action="store_true")
    s.add_argument("--revoke", action="store_true", help="os-key: stop trusting the key")
    s.add_argument("--console", action="store_true", help="show unframed console text")
    s.set_defaults(func=_checked)


def _checked(a: argparse.Namespace) -> int:
    n = ARGS[a.action]
    if (n >= 0 and len(a.args) != n) or (n < 0 and not a.args):
        print(f"usb {a.action}: wrong number of arguments", file=sys.stderr)
        return 2
    return run(a)
