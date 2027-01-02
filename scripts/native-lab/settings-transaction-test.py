#!/usr/bin/env python3
"""Exercise settings transactions without a compositor or a user service manager."""

import json
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
NIRI = """#!/usr/bin/python3 -B
import json
import sys
import os
from pathlib import Path

assert os.environ["NIRI_SOCKET"] == os.getcwd() + "/fake.sock"
args = sys.argv[1:]
if args == ["validate"]:
    sys.exit(int(Path("fail-validate").exists()))
state = Path("state")
outputs = json.loads(state.read_text())
if args == ["msg", "--json", "outputs"]:
    print(json.dumps(outputs))
    sys.exit()
assert args[:2] == ["msg", "output"]
cmd = " ".join(args[2:])
if cmd == Path("fail").read_text():
    sys.exit(1)
if cmd == Path("ignore").read_text():
    sys.exit()
name, key, *values = args[2:]
out = outputs[name]
if key == "on":
    out["logical"] = out["logical"] or {"scale": 1, "x": 0, "y": 0}
elif key == "off":
    out["logical"] = None
elif key == "position":
    out["logical"].update(x=int(values[-2]), y=int(values[-1]))
elif key == "scale":
    out["logical"]["scale"] = float(values[0])
elif key == "transform":
    out["logical"]["transform"] = values[0]
else:
    raise ValueError(args)
state.write_text(json.dumps(outputs))
"""
SYSTEMCTL = """#!/bin/sh
if [ "$2" = restart ]; then
    echo "$*" >> restarts
    [ ! -e fail-restart ]
else
    echo LoadState=loaded
fi
"""


def main():
    with tempfile.TemporaryDirectory(prefix="afloat-transactions-") as temp:
        work = Path(temp)
        (work / "bin").mkdir()
        for name, code in (("niri", NIRI), ("systemctl", SYSTEMCTL)):
            path = work / "bin" / name
            path.write_text(code)
            path.chmod(0o700)
        (work / "cfg/niri").mkdir(parents=True)
        (work / "cfg/xdg-desktop-portal").mkdir()
        (work / "cfg/niri/config.kdl").write_text("// isolated fixture\n")
        for name in ("fail", "ignore", "fake.sock"):
            (work / name).touch()
        (work / "state").write_text(json.dumps({
            "A": {"logical": {"scale": 1, "x": 0, "y": 0}},
            "B": {"logical": None},
        }))
        subprocess.run([
            "c++", "-std=c++23", "-pthread", "-I", ROOT / "native",
            ROOT / "native/system_control.cpp", Path(__file__).with_suffix(".cpp").resolve(),
            "-o", work / "test",
        ], check=True)
        subprocess.run([work / "test"], cwd=work, check=True, timeout=75, env={
            "PATH": str(work / "bin"), "HOME": temp,
            "XDG_CONFIG_HOME": str(work / "cfg"), "XDG_RUNTIME_DIR": temp,
            "NIRI_SOCKET": str(work / "fake.sock"),
        })


if __name__ == "__main__":
    main()
