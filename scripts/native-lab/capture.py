"""Record composed frames on the disposable display only."""
import atexit
import os
from pathlib import Path
import subprocess as sp
import sys
import time

runtime = Path(os.environ["XDG_RUNTIME_DIR"])
if (os.getenv("AFLOAT_ISOLATED_NIRI") != "1" or not str(runtime).startswith("/tmp/afloat-niri.")
        or not (runtime / os.environ["WAYLAND_DISPLAY"]).is_socket()
        or ":" + (runtime / "display").read_text().strip() != os.environ["DISPLAY"]):
    sys.exit("not an isolated display")
out = Path(sys.argv[1]).resolve()
out.mkdir()
app = os.environ["AFLOAT_NATIVE"]
activate = sys.argv[2:] == ["activate"]
ime = sys.argv[2:] == ["ime"]
if ime:
    profile = runtime.parent / "config/fcitx5"
    profile.mkdir()
    (profile / "profile").write_text("""[Groups/0]
Name=Default
Default Layout=us
DefaultIM=pinyin

[Groups/0/Items/0]
Name=keyboard-us
Layout=

[Groups/0/Items/1]
Name=pinyin
Layout=

[GroupOrder]
0=Default
""")
    with (out / "ime.log").open("xb") as log:
        fcitx = sp.Popen(["fcitx5", "-D", "--disable=notifications,clipboard"], stdout=log, stderr=sp.STDOUT)
    atexit.register(fcitx.wait, timeout=4)
    atexit.register(fcitx.terminate)
elif activate:
    # Limit GIO to one disposable application before sending Return.
    data = runtime / "fixture"
    os.environ.update(XDG_DATA_HOME=str(data), XDG_DATA_DIRS=str(data / "empty"))
    (data / "applications").mkdir(parents=True)
    (data / "empty").mkdir()
    (data / "applications/afloat-example.desktop").write_text(
        "[Desktop Entry]\nType=Application\nName=Afloat Example\nIcon=missing-example-icon\n"
        f"Exec=/usr/bin/touch {runtime}/activated\nCategories=Utility;\n")
else:
    os.environ.setdefault("AFLOAT_INDEX_DELAY_MS", "3000")


def shot(name):
    sp.run(["grim", out / f"{time.time_ns() // 1000000}-{name}.png"], check=True)


def send(*args):
    sp.run(args, check=True, timeout=6)


send("xdotool", "search", "--onlyvisible", "--class", "^niri$", "windowfocus")
with (out / "log").open("wb") as stream:
    proc = sp.Popen([app], stdout=stream, stderr=sp.STDOUT)
    try:
        for _ in range(200):
            if (runtime / "afloat-native.sock").is_socket():
                break
            time.sleep(.025)
        if os.getenv("AFLOAT_LAB_BIND") == "1":
            send("xdotool", "key", "Super_L+space")
        else:
            send(app, "open")
        if ime:
            for _ in range(240):
                log = (out / "log").read_bytes()
                if b"event=focus entered=1 editable=1" in log and b"event=settled" in log:
                    break
                time.sleep(.05)
            else:
                sys.exit("no focused editor in the isolated session")
            for _ in range(30):
                sp.run(["fcitx5-remote", "-s", "pinyin"], timeout=3)
                time.sleep(.15)
                if sp.check_output(["fcitx5-remote", "-n"], timeout=3).strip() == b"pinyin":
                    break
            else:
                sys.exit("pinyin not active in the isolated session")
            send("xdotool", "type", "--delay", "100", "nihao")
            time.sleep(.5)
            shot("candidates")
            send("xdotool", "key", "space")
            time.sleep(.5)
            shot("commit")
            send("xdotool", "type", "--delay", "100", "zaijian")
            time.sleep(.3)
            send(app, "close")
            time.sleep(1)
            send(app, "open")
            time.sleep(1)
            shot("return")
            send(app, "quit")
            proc.wait(timeout=4)
            sys.exit()
        if activate:
            time.sleep(2)
            shot("example")
            send("xdotool", "key", "Return")
            time.sleep(1)
            (out / "activation").write_text(str((runtime / "activated").stat()))
            send(app, "quit")
            proc.wait(timeout=4)
            sys.exit()
        for n in range(6):
            shot(f"opening{n}")
            time.sleep(.045)
        send("xdotool", "type", "--delay", "35", "term")
        time.sleep(.16)
        shot("typing")
        send("xdotool", "key", "Escape", "Escape")
        time.sleep(.12)
        send(app, "open")
        time.sleep(1)
        shot("reopen")
        time.sleep(2.5)
        shot("results")
        send("xdotool", "mousemove", "680", "450", "click", "--repeat", "12", "--delay", "45", "5")
        time.sleep(.45)
        shot("scroll")
        send("xdotool", "key", "--repeat", "24", "--delay", "50", "Down")
        time.sleep(.3)
        shot("deep")
        send("xdotool", "key", "Tab")
        time.sleep(.5)
        shot("category")
        send("xdotool", "key", "ISO_Left_Tab")
        send("xdotool", "type", "--delay", "50", "blender")
        time.sleep(.4)
        shot("filter")
        send("xdotool", "key", "Escape")
        time.sleep(.3)
        send("xdotool", "key", "Escape")
        time.sleep(1)
        shot("closed")
        send(app, "quit")
        proc.wait(timeout=4)
    finally:
        if proc.poll() is None:
            proc.terminate()
            proc.wait(timeout=4)
