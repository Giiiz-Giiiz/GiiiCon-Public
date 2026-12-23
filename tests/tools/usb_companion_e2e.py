"""End-to-end: the Python companion against the C device server (host simulator).

usage: usb_companion_e2e.py <giii_usb_sim> <fixtures/packages>
Run by ctest (needs only the standard library).
"""

from __future__ import annotations

import json
import sys
from pathlib import Path

from giii_tools.package import Entry, build
from giii_tools.usbproto import Client, DeviceError, ProcessTransport, Transport

SIM = sys.argv[1]
PKGS = Path(sys.argv[2])
LUA_HELLO = Path(__file__).resolve().parents[2] / "examples" / "lua" / "hello_ui"
failures = 0


def check(cond: bool, what: str) -> None:
    global failures
    if not cond:
        failures += 1
        print(f"FAIL: {what}", file=sys.stderr)


class Lossy(Transport):
    """Drops every n-th write: requests and chunks must survive by retry / rewind."""

    def __init__(self, inner: Transport, every: int) -> None:
        self.inner, self.every, self.n = inner, every, 0

    def write(self, data: bytes) -> None:
        self.n += 1
        if self.n % self.every:
            self.inner.write(data)

    def read(self, timeout: float) -> bytes:
        return self.inner.read(timeout)

    def close(self) -> None:
        self.inner.close()


def lua_package(version: str, extra_line: str = "") -> bytes:
    """examples/lua/hello_ui as an unsigned package, as `giii pack` would build it."""
    import json

    manifest = json.loads((LUA_HELLO / "manifest.json").read_text())
    manifest.pop("$schema", None)
    manifest["version"] = version
    files = []
    for f in sorted(LUA_HELLO.rglob("*")):
        if f.is_file() and f.name != "manifest.json":
            data = f.read_bytes()
            if f.name == "main.lua":
                data += extra_line.encode()
            files.append(Entry(f.relative_to(LUA_HELLO).as_posix(), data))
    return build(manifest, files)


def wait_for(c: Client, logs: list[dict], text: str) -> bool:
    for _ in range(40):
        if any(text in e.get("msg", "") for e in logs):
            return True
        c.pump(0.05)
    return False


def lua_over_usb(logs: list[dict], c: Client) -> None:
    """#10: a Lua package goes in over USB and runs, then is reloaded in place."""
    lua_id = "dev.giiicon.examples.lua.hello"
    r = c.install(lua_package("0.1.0"))
    check(r["id"] == lua_id, f"install lua {r}")
    c.run(lua_id)
    check(
        wait_for(c, logs, "hello from lua"), f"the Lua app printed over USB {logs[-5:]}"
    )
    r = c.install(lua_package("0.2.0", "\nprint('version 2 here')\n"))
    check(r["version"] == "0.2.0", f"update lua {r}")
    c.run(lua_id)  # the same app again: a hot reload, not a second instance
    check(wait_for(c, logs, "app reloaded"), "hot reload reported")
    check(wait_for(c, logs, "version 2 here"), "the new code runs")
    c.uninstall(lua_id)


def main() -> int:
    logs: list[dict] = []
    noise: list[bytes] = []
    t = ProcessTransport([SIM, "--noise", "--approve", "yes"])
    c = Client(t, on_log=logs.append, on_noise=noise.append)
    info = c.connect()
    check(info["link"] == "paired" and "free" in info, f"paired info {info}")
    check(
        b"simulated boot" in b"".join(noise),
        "boot text arrives as noise, not as frames",
    )
    check(c.packages() == [], "empty library")

    hello = (PKGS / "hello-unsigned.giii").read_bytes()
    r = c.install(hello)
    check(
        r["id"] == "dev.giiicon.tests.hello" and r["version"] == "0.1.0", f"install {r}"
    )
    ids = [p["id"] for p in c.packages()]
    check(ids == ["dev.giiicon.tests.hello"], f"listed {ids}")
    try:
        c.install(hello)
        check(False, "a second install of the same version is refused")
    except DeviceError as e:
        check(e.err == "GIII_ERR_EXISTS", f"same version again: {e}")

    c.dev(minutes=5)
    c.logs(True)
    c.run("dev.giiicon.tests.hello")
    for _ in range(10):
        c.pump(0.05)
    check(any(e.get("msg") == "app started" for e in logs), f"framed log line {logs}")
    lua_over_usb(logs, c)

    bk = c.backup("dev.giiicon.tests.hello")
    check(bk[:4] != b"" and len(bk) > 16, "backup bytes")
    check(c.restore("dev.giiicon.tests.hello", bk)["ok"], "restore")
    c.uninstall("dev.giiicon.tests.hello")
    check(c.packages() == [], "uninstalled")

    # A lossy link: every 4th write lost. Retries are de-duplicated, chunks rewind.
    c.transport = Lossy(t, 4)
    c.timeout = 0.3
    big = (PKGS / "hello-v2-signed.giii").read_bytes()
    r = c.install(big)
    check(r["version"] == "0.2.0", f"install over a lossy link {r}")
    check(len(c.packages()) == 1, "installed exactly once")
    c.transport = t
    c.timeout = 2.0

    # Themes (#23): the three samples, packed from their directories, go in over USB
    import tempfile

    from giii_tools.package import pack_dir

    themes = Path(__file__).resolve().parents[2] / "examples" / "themes"
    with tempfile.TemporaryDirectory() as tmp:
        for name in ("retro", "minimal", "large"):
            out = Path(tmp) / f"{name}.giii"
            check(pack_dir(themes / name, out, None).ok, f"pack theme {name}")
            r = c.install(out.read_bytes())
            check(r["id"] == f"dev.giiicon.themes.{name}", f"install theme {name}: {r}")
    listed = {p["id"]: p["type"] for p in c.packages()}
    check(
        all(
            listed.get(f"dev.giiicon.themes.{n}") == "theme"
            for n in ("retro", "minimal", "large")
        ),
        f"themes listed {listed}",
    )

    # Settings (#24): device A's portable settings, as a profile for device B
    exported = c.settings_export()
    flat = json.dumps(exported)
    check(
        exported["settings"].get("display.brightness") == 35,
        f"export has the owner's values {exported}",
    )
    for secret in (
        "sim-secret-pass",
        "sim-token-123",
        "sim-device-0001",
        "SimNet",
        "wifi",
        "token",
    ):
        check(secret not in flat, f"export leaked {secret}")
    from giii_tools import profile as profile_tool

    with tempfile.TemporaryDirectory() as tmp:
        exp = Path(tmp) / "exported.json"
        exp.write_text(flat)
        out = Path(tmp) / "mine.giii"
        check(
            profile_tool.pack(exp, out, "dev.me.settings-from-a", "From A").ok,
            "pack the export",
        )
        r = c.install(out.read_bytes())
        check(r["id"] == "dev.me.settings-from-a", f"install the profile on B: {r}")
    check(
        any(
            p["id"] == "dev.me.settings-from-a" and p["type"] == "profile"
            for p in c.packages()
        ),
        "profile listed",
    )

    # OS update (#28): the PC tool's image through the real update core.
    from giii_tools import ostool

    app = bytes((i * 7) & 0xFF for i in range(50000))
    k = ostool.dev_key()
    other = ostool.pack(app, "m5stack-core2", "0.2.0", 1, 1, "e2e", k)
    try:
        c.os_update(other)
        check(False, "other board refused")
    except DeviceError as e:
        check("for board m5stack-core2" in e.why, f"other board: {e}")
    check(c.info()["os"] == "0.1.0", "OS unchanged after a refusal")
    rep = c.os_update(ostool.pack(app, "m5stack-cores3-lite", "0.2.0", 2, 1, "e2e", k))
    check(rep.get("restart") is True, f"os update {rep}")
    inf = c.info()
    check(inf["os"] == "0.2.0" and inf["security"] == 2, f"new OS committed {inf}")
    check(inf["update"].startswith("committed"), f"update state {inf}")
    try:
        c.os_update(ostool.pack(app, "m5stack-cores3-lite", "0.3.0", 1, 1, "e2e", k))
        check(False, "security version below the floor refused")
    except DeviceError as e:
        check("security version 1 is below 2" in e.why, f"anti-rollback: {e}")
    c.bye()
    t.close()

    # The owner says no: nothing is exposed.
    t = ProcessTransport([SIM, "--approve", "no"])
    c = Client(t)
    c.hello()
    try:
        c.pair()
        check(False, "pairing declined")
    except DeviceError as e:
        check(e.err == "GIII_ERR_DENIED", f"declined: {e}")
    try:
        c.packages()
        check(False, "list without pairing")
    except DeviceError as e:
        check("not paired" in e.why, f"not paired: {e}")
    t.close()
    print("usb companion e2e:", "ok" if failures == 0 else f"{failures} failures")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
