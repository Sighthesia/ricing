"""Print a Markdown migration inventory. Reads tracked source; never launches a shell."""
import argparse
from pathlib import Path
import re
import subprocess

ROOT = Path(__file__).resolve().parents[1]

# Primary handoff, not the first package to consume a read-only snapshot.
HANDOFF = {
    "M1 通用控件": "Motion Color FontService TextSize Tr LazerTheme MotionTokens PopupInputArbitration",
    "M2 启动器": "LauncherService LaunchCountService ClipboardService NiriShortcutService NiriKeybindService",
    "M3 顶栏与窗口": ("BarLayoutService IslandService NiriService BarDebugState BarSeamState "
                     "WindowHintService WindowHintTriggerService"),
    "M4 设备": ("BatteryService LidService BrightnessService DesktopStandby VolumeService "
                "BluetoothService NetworkService SystemMonitorService"),
    "M5 通知与信息": ("NotificationService NotificationCenterBridge TransientMessageService "
                     "CalendarService LocationService WeatherService"),
    "M5 媒体": "MediaService MediaControlService NeteaseWebLyricsService SpectrumService RipplePulseService",
    "M6 设置与个性化": ("SettingsService SettingsOverlayBridge ColorSchemeService AppThemeService "
                        "ColorService WallpaperService ClockPlacementService"),
    "M7 宿主交接": "NativeBridge",
    "M8 会话": "SessionService",
}


def tracked(*paths):
    data = subprocess.check_output(["git", "ls-files", "-z", "--", *paths], cwd=ROOT)
    return [Path(s) for s in data.decode().split("\0") if s]


def names(values):
    return "、".join(f"`{s}`" for s in values) or "—"


def literals(path, pattern):
    text = path.read_text()
    block = re.search(pattern, text, re.S)
    if not block:
        raise ValueError(f"请核对声明格式：{path.name}")
    return re.findall(r'"([\w-]+)"', block[1])


def handlers(path):
    # Static declarations only. Use the registered instance's 'show' for
    # runtime signatures; an exported alias need not occur in these blocks.
    lines = (ROOT / path).read_text().splitlines()
    for i, line in enumerate(lines):
        start = re.match(r"^(\s*)(?:property IpcHandler \w+: )?IpcHandler\s*\{", line)
        if not start:
            continue
        block = []
        for body in lines[i + 1:]:
            if body.rstrip() == start[1] + "}":
                break
            block.append(body)
        source = "\n".join(block)
        target = re.search(r'^\s*target:\s*"([^"]+)"', source, re.M)
        declarations = re.findall(r"^\s*function\s+(\w+)\s*\(([^)]*)\)\s*(?::\s*(\w+))?", source, re.M)
        methods = [f"{name}({params.strip()}): {result or 'void'}" for name, params, result in declarations]
        yield target[1] if target else "待核对", path, methods


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("native", type=Path, nargs="?", default=ROOT, help="Native 源码树根目录（默认当前仓库）")
    args = parser.parse_args()
    print("# 迁移基线清单\n")
    print("由 scripts/native-inventory.py 读取工作树中已跟踪文件生成。"
          "注册不等于实际挂载，文件数和名称相同也不代表功能等价。阶段与验收见 [迁移计划](native-migration.md)。\n")
    groups = ["services", "modules/bar", "modules/lazerbar", "modules/lock"]
    sources = tracked("shell.qml", *groups)
    print("|目录（含子目录）|QML|JS|qmldir 中 singleton|")
    print("|---|---:|---:|---:|")
    registered = set()
    for group in groups:
        files = [p for p in sources if Path(group) in p.parents]
        singletons = [name for p in files if p.name == "qmldir"
                      for name in re.findall(r"^singleton\s+(\w+)", (ROOT / p).read_text(), re.M)]
        registered.update(singletons)
        print(f"|{group}|{sum(p.suffix == '.qml' for p in files)}|"
              f"{sum(p.suffix == '.js' for p in files)}|{len(singletons)}|")
    print("\n## 单例主责交接表\n")
    print("按职责分配，不要求逐文件翻译。只读适配可以前置，写入权和显示权仍按计划分别交接。\n")
    print("|工作包|原单例|")
    print("|---|---|")
    assigned = set()
    for package, entries in HANDOFF.items():
        assigned.update(entries.split())
        print(f"|{package}|{names(entries.split())}|")
    print(f"\n- 已注册但未分配：{names(sorted(registered - assigned))}")
    print(f"- 已分配但注册表中未找到：{names(sorted(assigned - registered))}")
    print("\n## 顶栏布局 ID\n")
    quick = literals(ROOT / "modules/bar/ShippedWidgets.js", r"\bvar ids\s*=\s*\[(.*?)\]")
    native = literals(args.native / "native/bar_state.cpp", r"vector<string> supported\s*\{(.*?)\}")
    print(f"- Quick（{len(quick)}）：{names(quick)}")
    print(f"- Native 声明（{len(native)}）：{names(native)}")
    print(f"- 仅 Quick：{names(sorted(set(quick) - set(native)))}")
    print(f"- 仅 Native：{names(sorted(set(native) - set(quick)))}")
    entries = sorted(entry for p in sources if p.suffix == ".qml" for entry in handlers(p))
    print(f"\n## 静态 IPC：{len(entries)} 个目标，{sum(len(row[2]) for row in entries)} 个方法\n")
    print("|目标|声明文件|源签名（省略返回类型记为 void；运行期以具名实例 show 为准）|")
    print("|---|---|---|")
    for target, path, methods in entries:
        print(f"|{target}|{path}|{names(methods)}|")
    print("\n## 逐目录核对索引\n")
    for folder in sorted({p.parent for p in sources if p.suffix in {".qml", ".js"}}):
        print(f"### {folder}\n")
        for suffix in [".qml", ".js"]:
            files = [p.stem for p in sources if p.parent == folder and p.suffix == suffix]
            if files:
                print(f"- {suffix}：{names(files)}")
        print()
    print("## 外部进程与构建边界\n")
    print("以下包含开发工具与隔离夹具，不等于发行依赖。按实际调用链区分随包交付、仅开发、替换与退役。\n")
    print(names(p for p in tracked("plugin", "scripts", "assets", "Assets")
                if p.suffix not in {".json", ".svg"} and "templates" not in p.parts))
    print("\n另核对 scripts/theming/templates、Assets/ColorScheme、图标目录、预编译着色器和仓库外调用者。")


if __name__ == "__main__":
    main()
