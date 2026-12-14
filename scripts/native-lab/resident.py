"""Sample a registered Afloat session at the outer, private Xvfb framebuffer.

Run after desktop-session.sh. Frames are reduced to hashes before recording;
the display is never sampled outside the disposable environment.
"""
import json
import os
from pathlib import Path
import subprocess as sp
import sys
import time
import zlib

import psutil
from Xlib import X, display


runtime = Path(os.environ["XDG_RUNTIME_DIR"])
if (os.getenv("AFLOAT_PRIVATE_SESSION") != "1" or os.getenv("AFLOAT_ISOLATED_NIRI") != "1"
        or not str(runtime).startswith("/tmp/afloat-niri.")
        or Path(os.environ["HOME"]) != runtime.parent / "home"
        or os.environ["DISPLAY"] != ":" + (runtime / "display").read_text().strip()
        or not (runtime / os.environ["WAYLAND_DISPLAY"]).is_socket()
        or Path(os.environ["NIRI_SOCKET"]).parent != runtime):
    sys.exit("requires desktop-session.sh in isolated Niri")
mode, dest = sys.argv[1:]
if mode not in ("desktop", "launcher", "quick"):
    sys.exit("mode: desktop, launcher or quick")
out = Path(dest).resolve()
out.mkdir(parents=True, exist_ok=False)
screen = display.Display().screen().root
events = (out / "events.jsonl").open("w", buffering=1)


def mark(event, **fields):
    print(json.dumps(dict(event=event, mono_us=time.monotonic_ns() // 1000, **fields)), file=events)


def snapshot(event):
    parent = psutil.Process(session.pid)
    tree = []
    for p in [parent, *parent.children(recursive=True)]:
        try:
            path = Path("/proc") / str(p.pid)
            stat = (path / "stat").read_text().rsplit(")", 1)[1].split()
            mem = {k: int(v.split()[0]) for k, v in (line.split(":", 1)
                   for line in (path / "smaps_rollup").read_text().splitlines()) if k in ("Pss", "SwapPss")}
            tree.append(dict(name=p.name(), pid=p.pid, major=int(stat[9]),
                             ticks=int(stat[11]) + int(stat[12]), **mem))
        except (OSError, psutil.NoSuchProcess):
            continue
    mark(event, tree=tree, hz=os.sysconf("SC_CLK_TCK"),
         psi=Path("/proc/pressure/memory").read_text(), available=psutil.virtual_memory().available)
    print(event, "PSS MiB", round(sum(p["Pss"] for p in tree) / 1024, 1), flush=True)


def frame():
    # Default 1280x800 lab output, 48px top bar. Omit both the clock
    # and the search caret. The lower strip measures motion, not text.
    return tuple(zlib.crc32(screen.get_image(100, y, 1080, 4, X.ZPixmap, 0xffffffff).data)
                 for y in (55, 735))


def owner():
    return sp.check_output(["scripts/afloat-ipc", "native", "status"], text=True, timeout=5).strip()


def opening(label):
    initial = owner()
    samples = []
    start = time.monotonic()
    client = None
    while time.monotonic() - start < 2.2:
        if client is None and time.monotonic() - start >= .25:
            sent = time.monotonic_ns() // 1000
            client = sp.Popen(["scripts/afloat-ipc", "launcher", "toggle"])
        strips = frame()
        samples.append((time.monotonic_ns() // 1000, *strips))
        time.sleep(.005)
    client.wait(timeout=5)
    samples = [[(stamp - sent) / 1000, *strips] for stamp, *strips in samples]
    final = owner()
    mark(label, sent=sent, frames=samples, owner_before=initial, owner_after=final)
    if initial != final:
        print(label, "owner changed during sample:", initial, "→", final, flush=True)
    for i, name in enumerate(("top", "bottom"), 1):
        changes = [b[0] for a, b in zip(samples, samples[1:]) if a[i] != b[i]]
        print(label, name, "changes", len(changes), "first/last ms", changes[:1], changes[-1:], flush=True)
    sp.run(["scripts/afloat-ipc", "launcher", "toggle"], timeout=5, check=True)
    time.sleep(2)


with (out / "shell.log").open("wb") as log:
    mark("spawn", mode=mode)
    session = sp.Popen(["scripts/afloat-session", "--" + mode], stdout=log, stderr=sp.STDOUT)
    try:
        time.sleep(6)
        # On a pressured system Quick may still own the first toggle at 6 s.
        # Preserve that observation; never label a Quick opening as Native.
        actual = owner()
        mark("initial_owner", actual=actual)
        deadline = time.monotonic() + 12
        while actual != mode and time.monotonic() < deadline:
            time.sleep(.5)
            actual = owner()
        mark("owner", actual=actual)
        print("owner", actual, flush=True)
        snapshot("before")
        opening("first")
        opening("reopen")
        snapshot("idle_start")
        time.sleep(5)
        snapshot("idle_end")
        with (out / "gate.log").open("wb") as gate:
            result = sp.run(["scripts/check-shell.sh", "--all"], stdout=gate, stderr=sp.STDOUT)
            mark("log_gate", status=result.returncode)
    finally:
        session.terminate()
        session.wait(timeout=12)
        mark("exit", status=session.returncode)
