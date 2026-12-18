# 壁纸取色与主题同步验证记录

对应规格：[`.specs/native-wallpaper-color.md`](../../../.specs/native-wallpaper-color.md)（AC-14 取色前半）。

## 验证环境与命令

- 隔离 Niri/Xvfb（1280×800，1×；`AFLOAT_LAB_SCALE=1.25` 时逻辑 1024×640、物理 1280×800）、私有 D-Bus、完全隔离的 `HOME`/XDG/缓存；不触碰宿主机硬件/音频、真实 `~/.config/afloat/*`、日用启动入口（`qs -c afloat`、`binds.kdl`、`misc.kdl`、`Afloat/Native/mode`）。
- 测试壁纸：`../wallpaper-lab/assets/wallA.png`（红/蓝/绿/黄四色测试卡 + 白圆）与 `wallB.png`（红/灰/白/黄测试卡 + 白圆），色相明显不同，便于对比取色结果。取色使用与 Quick 相同的 `scripts/theming/template-processor.py`（`--both --scheme-type faithful`，独立/托管同源）。
- 临时实验室脚本 `../lab-cm/`（未入库）：`standalone.py` 启动 `afloat-native --shell`，按场景写隔离 `settings.json` 的 `appearance`（`colorScheme`、`themeScheme`、`themeAdaptation`、`presetScheme`、`wallpaperPath`），等待 native trace，`grim` 截图并用 xdotool 打开媒体覆盖层/媒体弹层/launcher；`managed.py` 经真实 Quick 宿主（`qs -c afloat` + `AFLOAT_NATIVE_MODE=desktop`）托管新二进制，在隔离会话内修改设置触发宿主更新，并运行 `scripts/check-shell.sh --all`；`sheet.py` 拼图。
- 全程未新增或运行任何自动化测试套件。

```bash
# 构建
cd source && source ../env.sh && meson compile -C ../neon-build/build -j 2

# 独立 --shell 场景（faithful-A / faithful-B / light / reduced / noadapt / preset / missing / cache，1.25× 前加 AFLOAT_LAB_SCALE=1.25）
env PATH=/usr/bin:/bin:/usr/local/bin:$PATH \
  PYTHONPATH=/home/Sighthesia/.local/lib/python3.14/site-packages \
  AFLOAT_NATIVE=$(realpath ../neon-build/build/afloat-native) \
  scripts/isolated-session.sh scripts/isolated-niri-run.sh --command \
  /usr/bin/python3 ../lab-cm/standalone.py <scenario> <fresh-outdir>

# 托管真实 Quick 宿主（palette-dark / palette-light / palette-noadapt / palette-update / music-remote）
env PATH=/usr/bin:/bin:/usr/local/bin:$PATH \
  PYTHONPATH=/home/Sighthesia/.local/lib/python3.14/site-packages \
  AFLOAT_NATIVE=$(realpath ../neon-build/build/afloat-native) \
  scripts/isolated-session.sh scripts/isolated-niri-run.sh --command \
  /usr/bin/python3 ../lab-cm/managed.py <scenario> <fresh-outdir>

# 旧版 1a72bba6 兼容回归（同一 managed.py compat 场景，AFLOAT_NATIVE 指向 artifacts/launcher-1a72bba6）
env PATH=/usr/bin:/bin:/usr/local/bin:$PATH \
  PYTHONPATH=/home/Sighthesia/.local/lib/python3.14/site-packages \
  AFLOAT_NATIVE=$(realpath ../artifacts/launcher-1a72bba6/afloat-native) \
  scripts/isolated-session.sh scripts/isolated-niri-run.sh --command \
  /usr/bin/python3 ../lab-cm/managed.py compat <fresh-outdir>
```

## 验收结果

- **C1 独立取色与双壁纸差异**：`--shell` 在隔离空缓存启动，`palette_extract_start scheme=faithful cached=0` → `palette_applied source=python light=0 adapt=1`（耗时约 0.4–0.5 s，worker 线程不阻塞主循环）。wallA 与 wallB 生成不同调色板（faithful 暗半 `surface`：A `#0d2f30` 青绿 / B `#191d24` 深蓝灰；`primary`：A `#67e4d5` / B `#6795e4`；亮半 `surface`：A `#d7f4f1` / B `#e1e4ea`）；实拍中壁纸地板、顶栏背景与边线、顶栏强调（活动工作区/媒体胶囊进度/音量条）、媒体覆盖层封面块、媒体弹层纸面与焦点、launcher 卡面均随壁纸改变，A 呈青绿、B 呈蓝色，二者肉眼可辨。缓存命中第二轮（同一隔离缓存目录）：`palette_extract_start scheme=faithful cached=1` 紧接 `palette_applied source=cache`，未再 spawn（日志时间差 <1ms）。缺失/损坏壁纸路径（`missing`）：`palette_extract_start ... cached=0` → `palette_failed reason=status`，地板与顶栏回退原固定色（暗色 `#18171C` 顶栏/`#1c1b1f` 地板），界面完整不崩溃，无 `reject`。
- **C2 明暗/减弱/不适配/预设**：`light` 场景 `palette_applied source=python light=1 adapt=1`，地板与顶栏取亮半 `surface`（浅色）、文字取亮半 `onSurface`，媒体覆盖层封面取亮半 `primary`、金色 `#8A7000`，可读性正常。`reduced2`（`AFLOAT_REDUCED_MOTION=1`）：`wallpaper_settled mode=crop` 与 `palette_applied source=python` 到达后直接落定，无 100ms 地板过渡/揭示动画，画面与常规暗色一致。`noadapt`（`themeAdaptation=false`、无预设）：`palette_applied source=python light=0 adapt=0`，顶栏/弹层/覆盖层回到固定 Lazer 深色（顶栏 `#18171C`、封面 `#FF66AA`），但壁纸地板仍取 `mSurface`（青绿），与 Quick `bg = adapt ? mSurface : 固定`、`WallpaperBackground` 直读 `mSurface` 一致。`preset`（`presetScheme=Nord`）：`palette_applied source=preset light=0 adapt=1`，不启动提取（无 `palette_extract_start`），顶栏/地板使用 Nord 预设（`surface #2e3440`、`primary #8fbcbb`）。1.25×（`faithful-B-125`）：`bar_configure width=1024 height=48 scale=1.250`，调色板与地板缩放一致、无裁切。
- **C3 托管真实 Quick 宿主**：新二进制在真实宿主下 Quick 日志出现 `[native] palette subscribed 1`、`[native] mounted desktop v1 1`；native 侧 `palette_applied source=host light=0 adapt=1` + `palette_host light=0 adapt=1`，等待 Quick `Color` 初始化（启动后约 3.2 s）后截屏：顶栏背景为宿主壁纸派生的暗青绿 surface（与独立模式对 wallA 的结果一致，非固定 `#18171C`），壁纸/顶栏/边线协调。`light` 场景：`palette_host light=1 adapt=1`，顶栏浅色底深字可读。`noadapt` 场景：`palette_host light=0 adapt=0`，顶栏使用宿主 `look:` 的固定 Lazer 深色，壁纸仍完整绘制，无异常。热更新（`palette-update`）：运行中修改隔离 `settings.json`（`colorScheme=light`、`wallpaperPath=wallB`）→ 宿主重新下发 `look:` 与 `palette:`，native 依次 `palette_host light=0 adapt=1`（旧）→ `palette_host light=1 adapt=1`（新）与 `wallpaper_reveal_done boot=0`，截屏顶栏变为浅色调色板、壁纸切换为 wallB；托管场景 `log.txt` 中 `reject` 计数 0；`scripts/check-shell.sh --all` 退出码 **0**（`no QML errors, no service failures`）。托管真实宿主下的音乐覆盖层（`music-remote`）同样应用宿主派生的 `look`，与 `palette_host` 同步。
- **C4 旧版 `1a72bba6` 兼容**：旧二进制不输出 `palette:1`，新宿主不订阅/不发送 `palette:`（Quick 日志无 `palette subscribed`，仅既有订阅），`reject` 计数 0，Quick 自有顶栏与壁纸正常渲染；会话内 `scripts/check-shell.sh --all` 退出码 **0**。旧宿主（无 `palette:1`）下新二进制不发送 `palette:`，`applyStartupCache` 只读 Quick `colors.json` 作为地板回退、不存在时静默忽略，不阻止旧行为；新增能力在 `bridge.h` 白名单中仅 64 KiB 桶、146 字符纯 ASCII 载荷，非法长度/字符整行拒绝。
- **C5 构建/仓库/隔离**：`meson compile -C ../neon-build/build -j 2` 退出码 0；`bash scripts/check-theme-tokens.sh` 退出码 0；`python3 scripts/native-inventory.py | cmp - .specs/native-migration-inventory.md` 退出码 0（本轮未新增 QML 组件声明）；全程临时 `HOME`/私有缓存/私有总线/私有 Niri+Xvfb，未触碰日用启动入口、`lock-test.qml`、真实 `~/.config/afloat/*` 或宿主机硬件；未新增自动化测试。完整时序与日志摘录见 [`color.txt`](color.txt)。

![壁纸取色：独立暗/亮/1.25×/减弱/不适用/预设/缺失/缓存与托管真实宿主](color.png)

第 1 行：独立 `--shell` 暗色 wallA（青绿）与 wallB（蓝）、亮色、1.25×；第 2 行：`AFLOAT_REDUCED_MOTION=1`、`themeAdaptation=false`（固定顶栏 + 壁纸地板）、`presetScheme=Nord`、缺失壁纸回退；第 3 行：缓存第二轮命中、托管真实 Quick 宿主暗（wallA）/亮（wallB）/热更新（dark→light + wallB）；第 4 行：壁纸 A/B/亮色下覆盖层封面与金色、弹层纸面随 Look 变化。
