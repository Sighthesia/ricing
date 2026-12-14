"""Summarise raw event clocks. All post-IPC values in ms, memory in MiB."""
import json
from pathlib import Path
import re
import sys


def resident(path, marks):
    """Resident samples use one external clock, including the IPC client."""
    a, b = marks["idle_start"], marks["idle_end"]
    live = {p["pid"] for p in a["tree"]} & {p["pid"] for p in b["tree"]}

    def delta(field):
        start, end = (sum(p[field] for p in m["tree"] if p["pid"] in live) for m in (a, b))
        return end - start

    cpu = delta("ticks") * 1e8 / b["hz"] / (b["mono_us"] - a["mono_us"])
    print(path.name, "owner", marks["owner"]["actual"], "log gate", marks.get("log_gate", {}).get("status"),
          "survivors CPU %", round(cpu, 1) if live else "-", "maj", delta("major") if live else "-",
          "PSS/SwapPss", [round(sum(p[k] for p in b["tree"]) / 1024, 1) for k in ("Pss", "SwapPss")])
    for label in ("first", "reopen"):
        sample = marks[label]
        if sample.get("owner_before") != sample.get("owner_after"):
            print(label, "owner changed; excluding transition")
            continue
        if "owner_before" in sample:
            print(label, "owner", sample["owner_before"])
        frames = sample["frames"]
        for i, strip in enumerate(("top", "bottom"), 1):
            changes = [y[0] for x, y in zip(frames, frames[1:]) if x[i] != y[i]]
            first = round(changes[0], 1) if changes and changes[0] >= 0 else "-"
            print(label, strip, "first change", first, "changes", len(changes),
                  "max sampling interval", round(max(y[0] - x[0] for x, y in zip(frames, frames[1:])), 1))


def report(path):
    marks = {m["event"]: m for m in map(json.loads, (path / "events.jsonl").read_text().splitlines())}
    raw = (path / "shell.log").read_text(errors="replace")
    # Quickshell may colorize the category even when output goes to a file.
    raw = re.sub(r"\x1b\[[0-9;]*m", "", raw)
    native = "event=ipc" in raw
    clock = "mono_us" if native else "wall_ms"
    unit = 1000 if native else 1
    if "idle_end" not in marks:
        print(path.name, "incomplete; last mark:", list(marks)[-1])
        return
    if "tree" in marks["idle_end"]:
        return resident(path, marks)
    start, end = marks["idle_start"], marks["idle_end"]
    alive = start["pids"] and start["pids"] == end["pids"]
    cpu = (end["ticks"] - start["ticks"]) / start["hz"] * 1e8 / (end["mono_us"] - start["mono_us"])
    print(path.name, "ready", (marks["ready"]["mono_us"] - marks["spawn"]["mono_us"]) / 1000,
          "idle CPU %", round(cpu, 3) if alive else "-", "closed PSS/SwapPss",
          (end["pss"]/1024, end["swap_pss"]/1024) if end["pids"] else "-",
          "exit", marks.get("exit", {}).get("status"))
    for label in ("first", "reopen", "idle_open"):
        if label not in marks:
            continue
        if label + "_after" not in marks:
            print(label, "incomplete; see shell.log")
            continue
        sent = marks[label][clock] / unit
        before, after = marks[label + "_before"], marks[label + "_after"]
        events = {}
        swaps = []
        frame_costs = {}
        if native:
            for t, key, detail in re.findall(r"mono_us=(\d+) event=(\w+)([^\n]*)", raw):
                t = int(t) / 1000
                if sent <= t <= after[clock]/unit:
                    if key != "ipc" and "ipc" not in events:
                        continue
                    events.setdefault(key, t)
                    if key == "swap" and (shown := re.search(r"\btitles=(\d+)", detail)):
                        count = int(shown[1])
                        if count:
                            events.setdefault("first_title", t)
                        if count >= 9:
                            events.setdefault("nine_titles", t)
                    if key == "swap" and "settled" not in events:
                        swaps.append(t)
                    if key in ("frame_cost", "frame_thread"):
                        fields = {k: int(v) for k, v in re.findall(r"(\w+)=(\d+)", detail)}
                        frame_costs.setdefault(fields["frame"], {}).update(fields)
        else:
            times = re.findall(r"launcher.ipc.toggle t=(\d+)", raw)
            events["ipc"] = next(int(t) for t in times if int(t) >= sent)
            for line in re.findall(r"qml: swap (.*)", raw):
                stamp, phase, wave, body, focus, count, slots, ready, *shown = line.split()
                t = int(stamp)
                if not events["ipc"] <= t <= after[clock] or phase not in ("opening", "open"):
                    continue
                if "settled" not in events:
                    swaps.append(t)
                if float(wave) > 0:
                    events.setdefault("feedback", t)
                if focus == "true":
                    events.setdefault("focus", t)
                if shown and int(shown[0]):
                    events.setdefault("first_title", t)
                    if int(shown[0]) >= 9:
                        events.setdefault("nine_titles", t)
                    events.setdefault("first_app", t)
                    if int(shown[0]) >= 9 and ready == "true":
                        events.setdefault("viewport", t)
                if phase == "open":
                    events.setdefault("settled", t)
        base = events["ipc"]
        print(label, "send→ipc", round(base-sent, 2),
              {k: round(events[k]-base, 2) for k in ("feedback", "focus", "first_app", "viewport", "viewport_icons", "settled") if k in events},
              "gap", round(max(b-a for a,b in zip(swaps, swaps[1:])), 2) if len(swaps) > 1 else "-",
              "PSS", round(after["pss"]/1024, 1), "SwapPss", round(after["swap_pss"]/1024, 1),
              "maj", after["major"]-before["major"])
        # Legacy Native viewport used row centres; Quick counted any title
        # intersection. Compare like with like and include the client cost.
        if "first_title" in events:
            print(label, "from_send_ms",
                  {k: round(events[k]-sent, 2) for k in ("feedback", "focus", "first_title", "nine_titles")
                   if k in events})
        if native and label == "first":
            print("ready→send", round(sent - marks["ready"][clock] / unit, 2), "from_spawn_ms",
                  {k: round(events[k] - marks["spawn"][clock] / unit, 2)
                   for k in ("feedback", "first_title", "nine_titles") if k in events})
        # Only match a measured gap to its ending swap. The first swap has
        # no preceding gap and a late gap can be outside the profiling window.
        if frame_costs and len(swaps) > 1:
            gap, frame = max((b - a, n) for n, (a, b) in enumerate(zip(swaps, swaps[1:]), 2))
            if frame in frame_costs:
                print(label, "largest_gap_ms", round(gap, 2), "ending_frame", frame_costs[frame])


for name in sys.argv[1:]:
    report(Path(name))
