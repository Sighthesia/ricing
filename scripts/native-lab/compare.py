#!/usr/bin/env python3
"""Collect a local GPU comparison without opening a window in the user's session."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess as sp
import sys
import time

root = Path(__file__).resolve().parents[2]
os.chdir(root)
parser = argparse.ArgumentParser()
parser.add_argument("--shell", action="store_true", help="measure Native with a live bar alongside the launcher")
parser.add_argument("--no-prewarm", action="store_true", help="disable idle text shaping and renderer warmup")
parser.add_argument("--light-ipc", action="store_true", help="use scripts/afloat-ipc with the sibling v1 client")
parser.add_argument("--baseline-native", type=Path, help="compare two native builds instead of Quick vs Native")
parser.add_argument("--sample-cpu", type=int, help="pin only the sampler and its children, not the compositor")
parser.add_argument("--idle", action="store_true", help="add 900 s idle to each prewarmed run")
parser.add_argument("--rounds", type=int, default=2, choices=range(1, 11))
parser.add_argument("--resume", metavar="YYYYMMDD-HHMMSS", help="reuse finished samples from a previous run")
args = parser.parse_args()
if args.sample_cpu is not None and args.sample_cpu not in os.sched_getaffinity(0):
    parser.error("selected CPU is unavailable")
affinity = [] if args.sample_cpu is None else ["taskset", "--cpu-list", str(args.sample_cpu)]
if args.resume and not re.fullmatch(r"\d{8}-\d{6}", args.resume):
    parser.error("invalid run identifier")
dest = Path(os.getenv("AFLOAT_RESULTS", root.parent / "results")).resolve() / (args.resume or time.strftime("%Y%m%d-%H%M%S"))
if args.resume:
    if not dest.is_dir() or (dest / "comparison.txt").exists():
        parser.error("expected an unfinished result directory")
else:
    dest.mkdir(parents=True, mode=0o700)
print("原始采样：", dest, flush=True)
program = "afloat-native-shell" if args.shell else "afloat-native"
if args.shell and (root.parent / "afloat-native-controls").is_file():
    program = "afloat-native-controls"
if args.shell and (root.parent / "afloat-native-desktop").is_file():
    program = "afloat-native-desktop"
binary = Path(os.getenv("AFLOAT_NATIVE", root.parent / program)).resolve()
mode = ("shell" if args.shell else "launcher") + ("-cold" if args.no_prewarm else "")
os.environ["AFLOAT_LAB_LIGHT_IPC"] = "1" if args.light_ipc else "0"
if args.light_ipc:
    if not os.access(binary.with_name("afloat-native-ipc"), os.X_OK):
        sys.exit("请设置 AFLOAT_NATIVE 为带有 afloat-native-ipc 的发行包程序")
    mode += "-v1"
if args.shell:
    print("顶栏 + 启动器，模式：", mode, flush=True)
    os.environ.update(AFLOAT_NATIVE_SHELL="1", AFLOAT_PREWARM="0" if args.no_prewarm else "1")
else:
    os.environ.pop("AFLOAT_NATIVE_SHELL", None)
    if args.no_prewarm:
        os.environ["AFLOAT_PREWARM"] = "0"
    else:
        os.environ.pop("AFLOAT_PREWARM", None)
os.environ.pop("AFLOAT_STATE_DIR", None)
if not os.access(binary, os.X_OK):
    sys.exit(f"找不到启动器：{binary}")
programs = {"native": binary}
if args.baseline_native:
    programs["baseline"] = args.baseline_native.resolve(strict=True)
    for exe in programs.values():
        if not exe.is_file() or not os.access(exe, os.X_OK):
            sys.exit(f"不能执行：{exe}")
        if args.light_ipc and not os.access(exe.with_name("afloat-native-ipc"), os.X_OK):
            sys.exit("两个发行包都必须有轻量客户端")
    def digest(path):
        return hashlib.sha256(path.read_bytes()).hexdigest()

    metadata = {"cpu": args.sample_cpu, "mode": mode, "binaries": {k: digest(p) for k, p in programs.items()}}
    if args.light_ipc:
        clients = {digest(p.with_name("afloat-native-ipc")) for p in programs.values()}
        if len(clients) != 1:
            sys.exit("轻量客户端不同，不能隔离渲染差异")
        metadata["client"] = clients.pop()
    manifest = dest / "builds.json"
    if args.resume and (not manifest.exists() or json.loads(manifest.read_text()) != metadata):
        sys.exit("无法复用不同版本或调度条件的历史样本")
    manifest.write_text(json.dumps(metadata, indent=2) + "\n")
    print(metadata, flush=True)
elif args.resume and (dest / "builds.json").exists():
    sys.exit("本组为 Native 双版本对照，请指定 --baseline-native")
os.environ.update(AFLOAT_NATIVE=str(binary), AFLOAT_MATCHED="1", AFLOAT_LAB_ICONS=str(root / "modules/lazerbar/icons"),
                  QML_IMPORT_PATH=str(root), AFLOAT_WINDOW_HINT_TRIGGER_DISABLE="1")
if (root.parent / "noctalia-assets").is_dir():
    os.environ["AFLOAT_LAB_ASSETS"] = str(root.parent / "noctalia-assets")
for name in ("AFLOAT_INDEX_DELAY_MS", "AFLOAT_INDEX_FAIL", "AFLOAT_WARM", "AFLOAT_REDUCED_MOTION",
             "AFLOAT_DUPLICATE_FONTS", "AFLOAT_FONT", "QT_QUICK_BACKEND", "QSG_RENDER_LOOP"):
    os.environ.pop(name, None)
catalog = None
gpu = None
runs = []
incomplete = []
for i in range(args.rounds):
    for j, delay in enumerate((0, .09, 5) if args.baseline_native else (0, 5)):
        order = ["baseline" if args.baseline_native else "qml", "native"]
        if (i + j) % 2:
            order.reverse()
        for label in order:
            kind = "qml" if label == "qml" else "native"
            os.environ["AFLOAT_NATIVE"] = str(programs.get(label, binary))
            tag = f"{i+1}-{label}-wait{delay}"
            if affinity:
                tag = f"cpu{args.sample_cpu}-{tag}"
            if args.shell or args.no_prewarm or args.light_ipc:
                tag = f"{mode}-{tag}"
            path = dest / tag
            data = path / "data"
            idle = 900 if delay == 5 and args.idle else 3
            print(tag, flush=True)
            if args.resume and (data / "events.jsonl").is_file():
                previous = [json.loads(line)["event"] for line in (data / "events.jsonl").read_text().splitlines()]
                if "idle_end" not in previous or "exit" not in previous or ("idle_open_after" in previous) != (idle == 900):
                    sys.exit(f"不兼容的历史样本：{tag}，请去掉 --resume")
                print("复用已完成的采样：", tag, flush=True)
            else:
                sp.run(["scripts/isolated-session.sh", sys.executable, "scripts/native-lab/virtual.py", path,
                        *affinity, sys.executable, "scripts/native-lab/sample.py", kind, data, str(delay), str(idle)], check=True)
            log = (data / "shell.log").read_text(errors="replace")
            log = re.sub(r"\x1b\[[0-9;]*m", "", log)
            pattern = r'event=ready renderer="([^"]+)"' if kind == "native" else r'OpenGL VENDOR: .*?RENDERER: (.*?) VERSION:'
            renderer = re.search(pattern, log)
            device = renderer[1].strip() if renderer else "unconfirmed"
            print("Renderer:", device, flush=True)
            # Demand positive hardware evidence, not merely the absence of llvmpipe.
            if (not re.search(r"Radeon|AMD |Intel|NVIDIA|GeForce|Arc Graphics", device, re.I)
                    or re.search(r"llvmpipe|softpipe|swrast|software|swiftshader|lavapipe", device, re.I)
                    or (gpu is not None and gpu != device)):
                sys.exit("未确认两端使用同一硬件 GPU，停止。没有把软件渲染计入 GPU 结果。")
            gpu = device
            entries = (data / "catalog").read_bytes()
            if not entries or (catalog is not None and catalog != entries):
                sys.exit("应用目录不同，不能对比")
            catalog = entries
            events = [json.loads(line) for line in (data / "events.jsonl").read_text().splitlines()]
            if any(e["event"].endswith("_truncated") for e in events) or events[-1].get("status") not in ((0,) if kind == "native" else (0, -15)):
                incomplete.append(f"运行未完成：{tag}")
            if args.shell and kind == "native":
                if "event=bar_frame_callback" not in log or "event=bar_state connected=1" not in log:
                    incomplete.append(f"未确认顶栏绘制或私有 Niri 订阅：{tag}")
                if delay == 5 and not args.no_prewarm and "event=warm_end" not in log.split("event=opening")[0]:
                    incomplete.append(f"首次展开前预绘未完成：{tag}")
            result = sp.check_output([sys.executable, "scripts/native-lab/report.py", data], text=True)
            timings = [line for line in result.splitlines() if "send→ipc" in line]
            if len(timings) != (3 if idle == 900 else 2) or any(
                    key not in line for line in timings for key in ("'feedback'", "'focus'", "'first_app'", "'viewport'")):
                incomplete.append(f"焦点、帧或首屏记录不完整：{tag}")
            runs.append(tag + " " + device + "\n" + result)
            (dest / "partial.txt").write_text("\n".join(runs))
            print(result, flush=True)
if incomplete:
    sys.exit("\n".join(incomplete))
(dest / "partial.txt").rename(dest / "comparison.txt")
print("完成：", dest / "comparison.txt")
