"""Nest Niri on a private virtual Wayland output; no visible host surfaces."""
from contextlib import ExitStack
import os
from pathlib import Path
import signal
import subprocess as sp
import sys
import tempfile
import time

out = Path(sys.argv[1]).resolve()
out.mkdir(parents=True)
os.umask(0o077)
for key in ("DISPLAY", "WAYLAND_DISPLAY", "WAYLAND_SOCKET", "NIRI_SOCKET", "XAUTHORITY",
            "XDG_SESSION_ID", "QT_QPA_PLATFORM", "KWIN_DRM_DEVICES", "QT_WAYLAND_DISABLE_WINDOWDECORATION"):
    os.environ.pop(key, None)


def stop(proc):
    if proc.poll() is None:
        os.killpg(proc.pid, signal.SIGTERM)
        try:
            proc.wait(timeout=6)
        except sp.TimeoutExpired:
            os.killpg(proc.pid, signal.SIGKILL)
            proc.wait()


def spawn(name, *cmd, **env):
    with (out / (name + ".log")).open("xb") as log:
        proc = sp.Popen(cmd, stdout=log, stderr=sp.STDOUT, start_new_session=True, env=dict(os.environ, **env))
    stack.callback(stop, proc)
    return proc


def wait_display(name, proc, prefix):
    for _ in range(400):
        if proc.poll() is not None:
            break
        for item in runtime.glob(prefix):
            if item.is_socket():
                return item.name
        time.sleep(.05)
    sys.exit((out / (name + ".log")).read_text(errors="replace")[-1500:])


with tempfile.TemporaryDirectory(dir="/tmp", prefix="afloat-niri.") as tmp, ExitStack() as stack:
    for key in ("HOME", "XDG_RUNTIME_DIR", "XDG_CONFIG_HOME", "XDG_CACHE_HOME", "XDG_STATE_HOME", "XDG_DATA_HOME"):
        folder = Path(tmp) / ("runtime" if key == "XDG_RUNTIME_DIR" else key)
        folder.mkdir()
        os.environ[key] = str(folder)
    runtime = Path(os.environ["XDG_RUNTIME_DIR"])
    os.environ.update(DBUS_SYSTEM_BUS_ADDRESS="unix:path=/nonexistent", AFLOAT_ISOLATED_NIRI="1")
    parent = spawn("kwin", "kwin_wayland", "--virtual", "--width", "1680", "--height", "1000", "--socket", "parent")
    wait_display("kwin", parent, "parent")
    # Winit needs a mapped parent whose frame events keep flowing when idle.
    # Use Xwayland on the private virtual output, never the desktop DISPLAY.
    import select
    read_fd, write_fd = os.pipe()
    with (out / "xwayland.log").open("xb") as log:
        # Rootful Xwayland defaults to 640x480: a 1280x800 Niri capture
        # still looks complete, but pointer warps stop at (639, 479).
        x = sp.Popen(["Xwayland", "-geometry", "1440x900", "-displayfd", str(write_fd), "-nolisten", "tcp", "-noreset"],
                     stdin=sp.DEVNULL, stdout=log, stderr=sp.STDOUT, start_new_session=True,
                     pass_fds=(write_fd,), env=dict(os.environ, WAYLAND_DISPLAY="parent"))
    stack.callback(stop, x)
    os.close(write_fd)
    if not select.select([read_fd], [], [], 15)[0]:
        sys.exit("private Xwayland timeout")
    number = os.read(read_fd, 32).strip()
    os.close(read_fd)
    if not number.isdigit():
        sys.exit("private Xwayland failed")
    display = ":" + number.decode()
    config = Path(tmp) / "niri.kdl"
    config.write_text("prefer-no-csd\nhotkey-overlay { skip-at-startup; }\n")
    compositor = spawn("niri", "niri", "-c", str(config), DISPLAY=display)
    os.environ.update(WAYLAND_DISPLAY=wait_display("niri", compositor, "wayland-*"), QT_QPA_PLATFORM="wayland")
    sys.exit(sp.call(sys.argv[2:]))
