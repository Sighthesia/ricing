"""Private Niri sampling only. No assertions or desktop IPC."""
import hashlib
import json
import os
from pathlib import Path
import shutil
import signal
import subprocess as sp
import sys
import time

import psutil

kind, dest, wait, idle = sys.argv[1:]
out = Path(dest).resolve()
out.mkdir(parents=True, exist_ok=False)
runtime = Path(os.environ["XDG_RUNTIME_DIR"])
if (os.getenv("AFLOAT_ISOLATED_NIRI") != "1" or not str(runtime).startswith("/tmp/afloat-niri.")
        or not (runtime / os.environ["WAYLAND_DISPLAY"]).is_socket() or os.getenv("NIRI_SOCKET")):
    sys.exit("use scripts/isolated-session.sh scripts/isolated-niri-run.sh --command")
os.environ.update(AFLOAT_PERF_TRACE="1", QSG_INFO="1", DBUS_SYSTEM_BUS_ADDRESS="unix:path=/nonexistent",
                  PULSE_SERVER="unix:" + str(runtime / "pulse/native"),
                  PIPEWIRE_RUNTIME_DIR=str(runtime), PIPEWIRE_REMOTE="pipewire-0")
matched = os.getenv("AFLOAT_MATCHED") == "1"
if matched:
    # Freeze the real, visible GIO catalog for both hosts, without bringing
    # shell-only command rows or private user applications into either run.
    from gi.repository import Gio, GioUnix
    data = runtime / "shared"
    apps = data / "applications"
    apps.mkdir(parents=True)
    for name in ("icons", "pixmaps", "mime", "glib-2.0", "X11"):
        (data / name).symlink_to(Path("/usr/share") / name)
    # Fontconfig already scans /usr/share/fonts. Giving the tree a second
    # unique path charges a private cache rebuild to every cold process.
    if os.getenv("AFLOAT_DUPLICATE_FONTS") == "1":
        (data / "fonts").symlink_to("/usr/share/fonts")
    for entry in Gio.AppInfo.get_all():
        if entry.should_show() and isinstance(entry, GioUnix.DesktopAppInfo) and entry.get_id():
            shutil.copyfile(entry.get_filename(), apps / Path(entry.get_id()).name)
    (out / "catalog").write_text("\n".join(sorted(p.name for p in apps.iterdir())) + "\n")
    os.environ["XDG_DATA_DIRS"] = str(data)
native = kind == "native"
light_ipc = native and os.getenv("AFLOAT_LAB_LIGHT_IPC") == "1"
# A shell setting inherited from the desktop must never reroute the Quick
# baseline. The managed desktop is not part of this standalone comparison.
os.environ["AFLOAT_IPC_BACKEND"] = "native" if light_ipc else "quick"
if native:
    cmd = [os.environ["AFLOAT_NATIVE"]]
else:
    config = Path(os.environ["XDG_CONFIG_HOME"]) / "quickshell/afloat"
    config.mkdir(parents=True)
    for name in ("modules", "services", "Assets", "assets", "scripts"):
        shutil.copytree(name, config / name)
    shutil.copy("scripts/native-lab/Launcher.qml" if kind == "qml" else "shell.qml", config / "shell.qml")
    if matched and kind == "qml":
        service = config / "services/LauncherService.qml"
        service.write_text(service.read_text().replace("commands: LauncherAdapters.builtinCommands(),", "commands: [],"))
    if kind == "full":
        # Represent a reload in a private session, never a session-start lock.
        os.environ["XDG_SESSION_ID"] = runtime.parent.name
        key = hashlib.md5(bytes(config / "shell.qml")).hexdigest()
        cache = Path(os.environ["XDG_CACHE_HOME"]) / "quickshell/by-shell" / key
        cache.mkdir(parents=True)
        (cache / "startup-lock-session").write_text(runtime.parent.name)
    cmd = ["qs", "-c", "afloat"]

events = (out / "events.jsonl").open("w", buffering=1)


def mark(event, **data):
    print(json.dumps(dict(event=event, mono_us=time.monotonic_ns() // 1000,
                          wall_ms=time.time_ns() // 1000000, **data)), file=events)


def snapshot(label):
    stats = dict(pss=0, swap_pss=0, major=0, ticks=0)
    pids = []
    root = psutil.Process(proc.pid)
    for p in [root, *root.children(recursive=True)]:
        try:
            base = Path("/proc") / str(p.pid)
            stat = (base / "stat").read_text().rsplit(")", 1)[1].split()
            rollup = (base / "smaps_rollup").read_text().splitlines()
            for row in rollup:
                if row.startswith(("Pss:", "SwapPss:")):
                    stats["pss" if row.startswith("Pss:") else "swap_pss"] += int(row.split()[1])
            stats["major"] += int(stat[9])
            stats["ticks"] += int(stat[11]) + int(stat[12])
            pids.append(p.pid)
        except (FileNotFoundError, ProcessLookupError):
            pass
    mark(label, **stats, pids=pids, psi=Path("/proc/pressure/memory").read_text(),
         available=psutil.virtual_memory().available, load=os.getloadavg(), hz=os.sysconf("SC_CLK_TCK"))


def toggle(label):
    snapshot(label + "_before")
    offset = log.stat().st_size
    mark(label)
    sp.run(cmd + ["toggle"] if native and not light_ipc else ["scripts/afloat-ipc", "launcher", "toggle"],
           timeout=30, check=True, stdout=stream, stderr=sp.STDOUT)
    mark(label + "_return")
    time.sleep(2)
    # Do not toggle a swapped-out UI closed mid-reveal.
    if label not in ("close", "hide"):
        deadline = time.monotonic() + 20
        with log.open("rb") as reader:
            reader.seek(offset)
            observed = b""
            while time.monotonic() < deadline:
                observed += reader.read()
                if ((native and b"event=settled" in observed and b"event=viewport" in observed)
                        or (not native and b"[launcher][entry] end=open" in observed)):
                    break
                time.sleep(.1)
            else:
                mark(label + "_truncated")
    snapshot(label + "_after")


log = out / "shell.log"
with log.open("wb") as stream:
    if native and os.getenv("AFLOAT_WARM") == "1":
        mark("warm_start")
        sp.run(cmd + ["warm"], stdout=stream, stderr=sp.STDOUT, check=True, timeout=20)
        mark("warm_end")
    server = cmd
    env = os.environ.copy()
    if native and os.getenv("AFLOAT_NATIVE_SHELL") == "1":
        # Never use a socket inherited from the desktop. Only the resident
        # process gets --shell; timed IPC invocations stay ordinary clients.
        sockets = [p for p in runtime.glob("niri.*.sock") if p.is_socket() and not p.is_symlink()]
        if len(sockets) != 1:
            sys.exit("private Niri socket missing or ambiguous")
        env["NIRI_SOCKET"] = str(sockets[0])
        server = cmd + ["--shell"]
        mark("integrated", prewarm=env.get("AFLOAT_PREWARM", "1"))
    mark("spawn")
    proc = sp.Popen(server, env=env, stdout=stream, stderr=sp.STDOUT, start_new_session=True)
    try:
        deadline = time.monotonic() + 60
        while not (b"event=ready" in log.read_bytes() if native else b"Configuration Loaded" in log.read_bytes()):
            if proc.poll() is not None or time.monotonic() > deadline:
                sys.exit("startup failed: " + str(log))
            time.sleep(.005)
        mark("ready")
        time.sleep(float(wait))
        toggle("first")
        toggle("close")
        toggle("reopen")
        toggle("hide")
        snapshot("idle_start")
        time.sleep(float(idle))
        snapshot("idle_end")
        if float(idle) >= 900:
            toggle("idle_open")
    finally:
        if proc.poll() is None:
            os.killpg(proc.pid, signal.SIGTERM)
            try:
                proc.wait(timeout=12)
            except sp.TimeoutExpired:
                os.killpg(proc.pid, signal.SIGKILL)
                proc.wait()
        mark("exit", status=proc.returncode)
