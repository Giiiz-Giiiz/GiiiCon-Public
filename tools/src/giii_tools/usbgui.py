"""`giii usb gui`: a small window over the same protocol client as the CLI (#20).

For people who do not use a terminal: pick the port, connect (the device asks
its owner), then choose .giii files to install. Works wherever Python ships
Tk (Windows and macOS installers include it; on Linux install python3-tk).
"""

from __future__ import annotations

import queue
import threading
from collections.abc import Callable
from pathlib import Path
from typing import Any

from .usbproto import Client, DeviceError, open_transport


def _ports() -> list[str]:
    try:
        from serial.tools import list_ports  # type: ignore[import-not-found]
    except ImportError:
        return []
    return [p.device for p in list_ports.comports()]


def idle_pump(c: Client) -> None:
    """Between operations, still read the device: log lines and state changes."""
    if c.lock.acquire(blocking=False):
        try:
            c.pump(0.0)
        except OSError:
            pass
        finally:
            c.lock.release()


def main(port: str | None = None, sim: str | None = None) -> int:
    try:
        import tkinter as tk
        from tkinter import filedialog, messagebox, ttk
    except ImportError:
        print("Tk is not available in this Python; use the `giii usb` commands instead")
        return 1

    root = tk.Tk()
    root.title("GiiiCon USB")
    events: queue.Queue[Callable[[], None]] = queue.Queue()
    state: dict[str, Any] = {"client": None}

    top = ttk.Frame(root, padding=8)
    top.pack(fill="x")
    port_var = tk.StringVar(value=port or (_ports() or [""])[0])
    ttk.Label(top, text="Port").pack(side="left")
    ttk.Combobox(top, textvariable=port_var, values=_ports(), width=24).pack(side="left", padx=4)
    status = tk.StringVar(value="not connected")
    dev_var = tk.BooleanVar(value=False)

    tree = ttk.Treeview(root, columns=("version", "type", "origin"), height=12)
    tree.heading("#0", text="package")
    for col in ("version", "type", "origin"):
        tree.heading(col, text=col)
    tree.pack(fill="both", expand=True, padx=8)
    log = tk.Text(root, height=8, state="disabled")
    log.pack(fill="x", padx=8, pady=4)
    ttk.Label(root, textvariable=status).pack(fill="x", padx=8)

    def say(msg: str) -> None:
        log.configure(state="normal")
        log.insert("end", msg + "\n")
        log.see("end")
        log.configure(state="disabled")

    def work(fn: Callable[[Client], Any], done: Callable[[Any], None] | None = None) -> None:
        """Runs a device operation off the UI thread; the result comes back via the queue."""

        def run() -> None:
            c = state["client"]
            try:
                r = fn(c)
                events.put(lambda: done(r) if done else None)
            except (DeviceError, TimeoutError, OSError) as e:
                events.put(lambda e=e: (say(f"error: {e}"), messagebox.showerror("GiiiCon", e)))

        threading.Thread(target=run, daemon=True).start()

    def refresh(_: Any = None) -> None:
        def fill(pkgs: list[dict]) -> None:
            tree.delete(*tree.get_children())
            for p in pkgs:
                tree.insert(
                    "",
                    "end",
                    iid=p["id"],
                    text=p["id"],
                    values=(p["version"], p["type"], p["origin"]),
                )

        work(lambda c: c.packages(), fill)

    def connect() -> None:
        if state["client"] is not None:
            state["client"].bye()
            state["client"].transport.close()
        try:
            transport = open_transport(port_var.get() or None, sim)
        except (SystemExit, OSError) as e:
            messagebox.showerror("GiiiCon", str(e))
            return
        c = Client(
            transport,
            on_log=lambda e: events.put(lambda: say(f"[{e.get('lvl')}] {e.get('msg')}")),
            on_state=lambda s: events.put(lambda: status.set(f"{s.get('link')}: {s.get('op')}")),
            on_pending=lambda m: events.put(lambda: status.set("approve on the device...")),
        )
        state["client"] = c
        status.set("connecting: approve this PC on the device")

        def go(cl: Client) -> dict:
            info = cl.connect()
            if dev_var.get():
                cl.dev(minutes=30)
            return info

        work(
            go, lambda info: (say(f"connected to {info.get('name')} ({info.get('os')})"), refresh())
        )

    def install() -> None:
        files = filedialog.askopenfilenames(filetypes=[("GiiiCon package", "*.giii")])
        for f in files:
            blob = Path(f).read_bytes()

            def prog(done: int, total: int, name: str = Path(f).name) -> None:
                events.put(lambda: status.set(f"{name}: {done * 100 // total}%"))

            work(
                lambda c, b=blob, p=prog: c.install(b, progress=p),
                lambda r: (say(f"installed {r['id']} {r['version']}"), refresh()),
            )

    def selected() -> str | None:
        sel = tree.selection()
        return sel[0] if sel else None

    def uninstall() -> None:
        pkg = selected()
        if pkg and messagebox.askyesno("GiiiCon", f"Remove {pkg}?"):
            work(lambda c: c.uninstall(pkg), lambda r: (say(f"removed {pkg}"), refresh()))

    def run_app() -> None:
        pkg = selected()
        if pkg:
            work(lambda c: c.run(pkg), lambda r: say(f"started {pkg}"))

    def backup() -> None:
        pkg = selected()
        out = pkg and filedialog.asksaveasfilename(initialfile=f"{pkg}.gbk")
        if pkg and out:
            work(lambda c: Path(out).write_bytes(c.backup(pkg)), lambda r: say(f"saved {out}"))

    def restore() -> None:
        pkg = selected()
        src = pkg and filedialog.askopenfilename(filetypes=[("backup", "*.gbk")])
        if pkg and src:
            blob = Path(src).read_bytes()
            work(lambda c: c.restore(pkg, blob), lambda r: say(f"restored {pkg}"))

    ttk.Checkbutton(top, text="developer session", variable=dev_var).pack(side="left")
    ttk.Button(top, text="Connect", command=connect).pack(side="left", padx=4)
    bar = ttk.Frame(root, padding=8)
    bar.pack(fill="x")
    for label, cmd in (
        ("Install...", install),
        ("Remove", uninstall),
        ("Run", run_app),
        ("Backup...", backup),
        ("Restore...", restore),
        ("Refresh", refresh),
    ):
        ttk.Button(bar, text=label, command=cmd).pack(side="left", padx=2)

    def poll() -> None:
        while not events.empty():
            events.get()()
        c = state["client"]
        if c is not None and not c.lock.locked():
            threading.Thread(target=idle_pump, args=(c,), daemon=True).start()
        root.after(100, poll)

    root.after(100, poll)
    root.mainloop()
    if state["client"] is not None:
        state["client"].bye()
        state["client"].transport.close()
    return 0
