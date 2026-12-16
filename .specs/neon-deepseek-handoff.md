# Neon → DeepSeek-Flash 交接文档（Afloat Native 迁移）

**交接基线**：分支 `feat/native-release`，代码提交 `e6331612`（相对 `Native → Neon` 交接基线 `d5a68da7` 新增 15 次已验证提交，均已推送远端）。
**工作目录**：`/home/Sighthesia/0_Files/Projects/Quickshell/afloat/.agent-workflow/tasks/native-migration/source`
**总路线图**：[`.specs/native-migration.md`](native-migration.md) · **实拍证据索引**：[`docs/native-launcher/shell/README.md`](../docs/native-launcher/shell/README.md)

---

## 1. 现状与已完成工作包（已实拍验收）

以下 7 个工作包已在隔离 Niri / 隔离 KWin 中完成实拍、追踪日志、`scripts/check-shell.sh --all`（退出码 0）与旧版 `1a72bba6` 兼容回归，**未修改任何日用启动入口**：

1. **M3 全屏自动隐藏与边缘唤回**（`61a42fd0` / `92dfc84e`）：`native/fullscreen_reveal.h`、`Bar` 升至 `ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY`、离散 `syncInputRegion()`、`bar-fullscreen:1`。见 [`.specs/native-bar-fullscreen.md`](native-bar-fullscreen.md)。
2. **M3 多输出顶栏生命周期与热插拔**（`10ad0fa8` / `e095e0e6`）：进程级共享 `BarHost` + 逐输出 `Bar` / `Flyout` / `ToastStack` / `Panel` 绑定、输出移除同步销毁、`multi-output` 能力握手（双屏拒绝旧版不循环）。见 [`.specs/native-bar-multioutput.md`](native-bar-multioutput.md)。
3. **M3/M4 设备弹层与顶栏右键上下文菜单**（`9eb57a6f` / `1c198c25`）：`native/device_state.h`、`bar-devices:1`、亮度滑条/滚轮、电量与合盖策略（含 sysfs 回退）、网络/Wi-Fi、蓝牙悬停弹层及分组右键菜单。见 [`.specs/native-bar-devices.md`](native-bar-devices.md)。
4. **M3 长按 Super 窗口提示弹层**（`46669dbf` / `1ebf1f17`）：`bar-hint:1`、`Control::Hint`（不抢占键盘独占）、点击卡片直调 `Niri::focusWindow`、全屏态自动固定与收起。见 [`.specs/native-bar-hint.md`](native-bar-hint.md)。
5. **M3 顶栏视觉与配置热同步、溢出标记与托盘子菜单桥**（`9885191c` / `d1b50848` / `c9e9f620`）：共享屏幕圆角遮罩（4×4 超采样纯黑角块，全屏收起保留）、扩展纯 ASCII `bar-layout:`、窄屏 `…` 溢出标记、托盘二级菜单 4px 走廊输入桥与 `240ms InOutQuad` 退场曲线（同时修复 `scripts/tray-dbus-fixture.py`）。见 [`.specs/native-bar-parity.md`](native-bar-parity.md)。
6. **M5 托管通知中心与 ToastStack UI 交接**（`3faa6f78` / `18dc0322`）：`bar-notices:1`、`Notices::applyRemoteSnapshot` 与意图回流、单显示者隐藏 Quick `NotificationHost`、`native stop` 无缝回退。见 [`.specs/native-notices-ui.md`](native-notices-ui.md)。
7. **M5 时钟、日历日程、世界时钟与天气弹层**（`6909a8bf` / `e6331612`）：`bar-calendar:1`、C++ 侧 GLib 逐秒本地/世界时钟（关闭零唤醒）、本地化天气条、月历事件圆点、选日筛选与完成态回写。见 [`.specs/native-calendar-popup.md`](native-calendar-popup.md)。

---

## 2. 固定环境、构建命令与验收门禁

### 固定路径（不得修改上游依赖）

- 源码目录：`/home/Sighthesia/0_Files/Projects/Quickshell/afloat/.agent-workflow/tasks/native-migration/source`
- 编译目录：`../neon-build/build`（产物 `../neon-build/build/afloat-native`）
- 固定 Noctalia v5.7.0（只读）：`../../native-launcher/deps/noctalia`
- 头文件与 pkgconfig：`../../native-launcher/deps/usr/include`、`../../native-launcher/deps/usr/share/pkgconfig`
- 旧版回归对照二进制：`../artifacts/launcher-1a72bba6/afloat-native`
- 隔离 Python（含 `cv2`/`numpy`）：`../python`

### 增量编译（必须始终带 `CPATH` 与 `PKG_CONFIG_PATH`，否则缺少 `nlohmann/json.hpp`）

```bash
env CPATH="$(realpath ../../native-launcher/deps/usr/include)" \
    PKG_CONFIG_PATH="$(realpath ../../native-launcher/deps/usr/share/pkgconfig)" \
    meson compile -C ../neon-build/build -j 4
```

### 隔离 Niri 实拍与日志捕获

```bash
env PYTHONPATH="$(realpath ../python)" \
    AFLOAT_NATIVE="/path/to/wrapper-or-binary" \
    scripts/isolated-session.sh scripts/isolated-niri-run.sh \
    --command scripts/native-lab/controls-session.sh \
    scripts/native-lab/desktop-session.sh \
    python3 /path/to/verify_script.py /path/to/out_dir
```

- **捕获 Native `trace()`（stderr）**：Quickshell `Process` 会丢弃子进程 stderr，验收脚本须使用 2 行 wrapper 脚本作为 `AFLOAT_NATIVE`：`#!/usr/bin/env bash` + `exec ".../neon-build/build/afloat-native" "$@" 2>>"$AFLOAT_NATIVE_STDERR_LOG"`。
- **双屏验证**：`kwin_wayland --virtual --output-count 2 --width 1024 --height 640` + `kscreen-doctor`；临时目录前缀须为 `/tmp/afloat-niri.XXXXXX/runtime` 且导出 `AFLOAT_ISOLATED_NIRI=1` 与 `PYTHONPATH="$(realpath ../python)"`，确保 `scripts/check-shell.sh --all` 仅检查私有会话日志而不读取宿主机 `/run/user/1000`。
- **关键提醒**：`scripts/check-shell.sh --all` 必须在 `scripts/afloat-session --desktop` **仍存活时**执行（停止进程后再跑会返回 2）。

### 每包必须通过的硬门禁（禁止新增或运行自动化测试框架）

1. **视觉实拍**：用 `grim` 截实帧并亲自打开图像核验布局、文字、高亮、圆角、遮罩、退场与无双份 UI；严禁仅凭退出码宣称通过。
2. **日志门禁**：隔离会话内 `scripts/check-shell.sh --all` 退出码 `0`（`no QML errors, no service failures`）。
3. **旧版回归**：用 `AFLOAT_NATIVE="$(realpath ../artifacts/launcher-1a72bba6/afloat-native)"` 跑同路径，确认不订阅新能力且零报错。
4. **仓库一致性**：`bash scripts/check-theme-tokens.sh` 与 `python3 scripts/native-inventory.py | cmp - .specs/native-migration-inventory.md` 均通过（若修改了 QML IPC/组件声明，先更新 `.specs/native-migration-inventory.md`）。
5. **提交规范**：按逻辑工作包做英文 Conventional Commit（`feat(native): ...` + `docs(native): ...`），并保留证据图、追踪日志与 `.specs/*.md` 勾选记录。

---

## 3. 已确立的架构与协议范式（必须严格沿用）

### 3.1 桥接协议规范（`services/NativeBridge.qml` ↔ `native/bridge.h` / `native/main.cpp`）

| 能力/行前缀 | 方向 | 上限 | 约定 |
|---|---|---|---|
| `hello:1:ordered-receipts[:bluetooth]:multi-output` | Native → Quick | 常规行 | `multi-output` 缺席时多屏在 `yielded` 前直接拒绝，不重启循环 |
| `bar-layout:1` / `bar-layout:<JSON>` | 双向 | 64 KiB | **必须保持纯 ASCII**（`NativeBridge.qml` 校验 `/[^ -~]/`），扩展字段须可选以兼容 `1a72bba6` |
| `bar-fullscreen:1` / `bar-fullscreen:<JSON>` | 双向 | 64 KiB | 逐输出 `{fullscreen, pinned}` + `enabled` |
| `bar-devices:1` / `bar-devices:<JSON>` | 双向 | 64 KiB | 只读快照，**严禁下发 Wi-Fi 密码/凭据**；用户操作经白名单意图回流 |
| `bar-hint:1` / `bar-hint:<JSON>` | 双向 | 64 KiB | 长按 Super 提示；`Control::Hint` **严禁**调用 `setPin(true)`（不能抢占 Niri 组合键输入） |
| `bar-notices:1` / `bar-notices:<JSON>` | 双向 | 64 KiB | 最多 40 条，不把通知正文写进常规日志；Quick 暂保 D-Bus `org.freedesktop.Notifications` 唯一拥有者 |
| `bar-calendar:1` / `bar-calendar:<JSON>` | 双向 | 64 KiB | 低频同步（仅事件/时区/天气变更时发），**禁止每秒推 IPC**；逐秒刷新在 C++ 侧仅弹层打开时运行 |

新增任何 `bar-*:<JSON>` 协议时，须同步检查 4 处：
1. `native/bridge.h` 的 64 KiB 放行白名单；
2. `native/main.cpp` 在 `mounted` 后发送订阅令牌，并在命令分发处处理；
3. `services/NativeBridge.qml` 增加 `barXxxRequested`（重启 `reconcile()` 时重置为 `false`）、用 `Qt.callLater` 合并发送，并对旧版未订阅子进程保持零副作用；
4. 所有从 Native 回流到 Quick 的参数经 `encodeToken` / `decodeURIComponent` 编码且做白名单校验。

### 3.2 视觉、动效与并发范式

- **视觉语言（必读 `.agents/skills/lazer-ui-style/SKILL.md`）**：
  - 主面板外框保持锐角（`radius: 0`），顶部 48px 标题栏配 4px 强调色左轨；内部卡片/开关/滑条/按钮采用 `radius: 4–6`；复用 `native/style.h` 的颜色、字号与 `MotionTokens` 时长（`fast=100`、`travel=160`、`slowMs=240`、`scrollMs=300`）。
  - 弹层退场与子菜单折叠用 `Tween::advanceInOut(slowMs, reduce)`；禁止用透明度替代几何揭示；所有动效服从 `reduce`（减弱动效）。
  - 主循环（Wayland 线程）**严禁**执行阻塞 I/O、D-Bus 同步调用或命令行子进程——后台服务一律沿用 `audio.cpp` / `tray.cpp` / `notices.cpp` 的 `eventfd + std::jthread + 不可变 Snapshot + drain()` 模型。

---

## 4. DeepSeek-Flash 可直接连续推进的工作队列

请严格按以下顺序逐包推进（每包均先写 `.specs/<pkg>.md` → 实现 → 隔离 Niri 实拍 → 门禁验收 → 提交）：

### 工作包 A · M5 媒体弹层与歌词行补齐（`bar-media:1`，AC-11 常规部分）

- **目标**：让托管模式下的媒体组件与 `Flyout::music()` 具备与 Quick `MediaService` / `LyricsService` / `BarMediaPopup` 等价的封面兜底与实时歌词展示（不含频谱/音乐覆盖层）。
- **参考文件**：`services/MediaService.qml`、`services/LyricsService.qml`、`modules/bar/widgets/Media.qml`、`native/controls.cpp`（`Flyout::music`）、`native/bar.cpp`（`id == "media"`）、`native/media.h/.cpp`。
- **实现要点**：
  1. 订阅 `bar-media:1`：由 `NativeBridge.qml` 在元数据/封面/当前歌词行变化时发布轻量只读快照（`playing`、`title`、`artist`、`album`、`artPath`（仅本地路径）、`lyricLine`、`nextLyricLine`、`sourceIdentity`），不每秒推进度（进度继续由 `native/media.cpp` 本地估算或仅在 seek/play-pause 边界同步）。
  2. 浏览器播放器缺 MPRIS `artUrl` 时使用 `MediaService` 的本地缓存封面兜底；切歌时不闪烁、不重复解码失效临时文件（遵守 `.agents/skills/lazer-data-sync/SKILL.md`）。
  3. 媒体弹层底部增加 1–2 行当前/下一句歌词条（无歌词时自动收起，不占空位）；暂停或无播放器时停止高频刷新。
- **验收要点**：隔离会话内模拟/注入播放器状态与歌词快照，实拍顶栏媒体胶囊 + 弹层封面/歌词/切歌/暂停退化，旧版 `1a72bba6` 兼容，`check-shell.sh --all` 退出码 0。

### 工作包 B · M2 启动器与 M1 通用件收口（AC-03 / AC-04 / AC-05）

- **目标**：逐项对照 `.specs/native-migration.md` AC-04 与 AC-05，消除常用三模式（应用/命令/剪贴板/快捷键搜索）对 `classic` 的回跳。
- **参考文件**：`native/panel.cpp`、`native/sources.cpp`、`native/clip_preview.h`、`native/confirmation.h`、`native/shortcut_parser.h`、`services/LauncherService.qml`、`services/ClipboardService.qml`、`services/NiriKeybindService.qml`。
- **实现要点**：
  1. 逐项核查剪贴板模式：左右预览区、长文本全文滚动、图像异步加载与取消、单条删除、复制与失败重试反馈（严禁将真实剪贴板内容写入仓库或日志，仅用隔离会话临时写入的测试条目）。
  2. 核查快捷键解析与搜索、内置命令确认与取消归还焦点（`PowerConfirmOverlay` / `confirmation.h`，隔离环境只核对意图不执行真实电源动作）、输入法预编辑复位与连续快速开关无丢字/残留焦点。
  3. 核查减弱动效（`AFLOAT_REDUCED_MOTION=1`）、明暗配色与 `1.25×` 缩放下的表现。
- **验收要点**：隔离 Niri 实拍剪贴板预览/删除/复制、命令确认取消、快速开关压测，对照记录落盘至 `docs/native-launcher/parity/`。

### 工作包 C · M6 托管设置中心扩容（AC-13）

- **目标**：在托管单写入者（Quick 仍写 `settings.json`，Native 发意图）架构下，将 `native/preferences.cpp` + `services/NativePreferences.js` 从当前 3 页（`appearance` / `bar` / `notifications`）扩展覆盖剩余设置域。
- **关键坑位提示（已核实）**：
  - `native/preferences.cpp` 当前硬编码了 `sections[3]`（第 160、228、346 行附近）。**第一步**须把 `sections[3]` 重构为动态 `std::vector<Section>`，由 `prefs:` 快照中的 `sections` 数组及每节图标名驱动，再扩展页面。
  - 参考 `services/SettingsService.qml`（第 587–749 行）已声明的配置分组：`controls`、`power`、`media`、`tray`、`widgetSettings.clock`、`widgetSettings.activeWindow`，以及 `widgetInstanceSettings`（注意 `widgetSettings.activeWindow` 是驼峰，实例级配置在 `widgetInstanceSettings["brightness:0"]` 等键下，读取一律走 `SettingsService.widgetSettingsObject`）。
- **实现要点**：
  1. 复用已有 `toggle` / `slider` / `choice` / `text` / `font` 行控件与 `changed`/`reset`/`enabled`/`note`（联动禁用原因）元数据契约，不另造第二套控件。
  2. 每扩一页都在隔离 Niri 中验证「打开设置 → 改值 → 实际顶栏/服务即时变化 → 重启回读 → 回退 Quick 仍可用」。
- **验收要点**：实拍新增页面、搜索过滤、联动禁用态、重置按钮与重启回读，`check-shell.sh --all` 退出码 0。

### 工作包 D · M4 独立模式设备后端补齐（AC-08 / AC-09 后端部分）

- **目标**：为未来脱离 Quick 的 `--shell` 独立模式补齐原生设备后端（仅新增 `native/` 独立后端，**不改变托管模式单写入者行为**）。
- **实现要点**：
  1. 严格沿用 `native/audio.cpp` / `native/tray.cpp` / `native/notices.cpp` 的 `eventfd + std::jthread + Snapshot + drain()` 模板。
  2. 分域补齐独立模式只读与控制回读：
     - **UPower / logind**（电量、充放电率、预计时长、合盖抑制状态，无总线时优雅回退 sysfs）；
     - **NetworkManager**（有线/无线链路、Wi-Fi 列表、开关/扫描，权限拒绝/服务不可用时保留原因并结束忙碌态）；
     - **BlueZ**（适配器状态、扫描、已配对/已连接设备与电量，无适配器时清晰降级）；
     - **brightnessctl / backlight**（非阻塞子进程或 sysfs 读数，隔离验证一律用 `$XDG_RUNTIME_DIR/mock-bin` 假桩，**严禁**改动宿主机真实亮度/Wi-Fi/蓝牙/电源策略）。
  3. 托管模式下继续以 `bar-devices:1` 快照为准（单写入者），仅当 `!config.managed` 时启用独立后端。

---

## 5. 加强指导与硬停止边界（3 个未奠基区）

以下 3 个领域**尚未由前沿模型完成首版范式奠基**。按全局规范与 `~/.agents/policies/model-capabilities.md`，**`deepseek-flash` 只允许执行下述“允许范围”内的只读预研与非视觉脚手架；到达“停止并交回前沿模型”红线时必须停下汇报证据，不要自行硬闯。**

### 区域 1 · 壁纸波纹转场、音乐覆盖层与频谱/节拍动效（AC-11 视觉、AC-14 前半）

- **为什么不能直接做首版**：`native/` 目前没有桌面底层壁纸表面（`LAYER_BACKGROUND`）、波纹转场渲染、多屏无黑帧切换及频谱/节拍高审美视觉范式；且 `.agents/skills/lazer-motion-perf/SKILL.md` 与 `AGENTS.md` 有严格约束（高帧率、逐帧昂贵边界、避免 Qt/Mesa 已知着色器与缓存陷阱、禁止用简陋近似替代真实波形/节拍）。
- **允许 `deepseek-flash` 提前做的准备**：
  1. **只读调研与算法剥离评估**：阅读 `plugin/src/beattracker/`、`modules/lazerbar/WallpaperReveal.qml`、`modules/lazerbar/WallpaperBackground.qml`、`modules/lazerbar/MusicOverlay.qml` 与 `modules/bar/DockzoneSpectrum.qml`，梳理纯 C++ 无 Qt 节拍追踪算法接口与数据流；
  2. 产出 `.specs/native-wallpaper-beat-prep.md`，列出 Noctalia 当前已提供的底层渲染原语（Shader / Texture / Surface layer）、缺口清单与多屏无黑帧切换约束。
- **停止并交回前沿模型红线**：
  - **不要**自行起版实现壁纸波纹 Shader/渲染表面、音乐覆盖层视觉设计或频谱动效曲线；准备好上述预研文档后交回前沿模型做第一版视觉奠基。

### 区域 2 · 配置单写入者切换与脱离 Quick 独立会话收口（AC-14 后半、AC-15 / AC-16）

- **为什么需前沿模型定契约**：从“Quick 唯一写 + Native 发意图”切到“Native 原子写 `settings.json` / `layout.json` + 外部主题/Niri include 受管写入 + 无 Quick 独立 IPC 与回退”，任何字段丢失、双向监听回环或半更新都会破坏用户真实配置。
- **必须遵守的不变量（做预研/只读工具时即刻执行）**：
  1. **键桶稳定**：状态路径按 `-c afloat` 对应 `by-shell/<md5>` 桶解析，绝不用工作树路径生成新桶。
  2. **未知字段与重复实例保真**：任何 JSON 读写都必须做合并写回（保留未知 key、原有数组顺序、重复 `instanceKey`），经临时文件 `fsync + rename` 原子替换，写入前带版本备份。
  3. **禁止双向文件监听回环**：同一文件同一时刻只能有一个写入者；切换前后不能同时启用 Quick 与 Native 双向 `watchChanges` 互写。
  4. **Niri 与外部主题**：先输出到私有临时目录与 Quick 产物做逐行 diff，保留用户非受管注释与自定义段，严禁直接覆盖真实 `~/.config/niri/` 或回写旧 Muse 配置。
- **允许 `deepseek-flash` 提前做的准备**：
  - 编写只读的私有目录 `settings.json` / `layout.json` 往返保真演练脚本（覆盖未知字段、重复实例与旧版字段）和 `native/config_snapshot.cpp` 缺失字段覆盖率盘点；
  - 盘点 `scripts/afloat-ipc` 与 `native/ipc_client.cpp` 的 10 个目标 / 41 个方法签名差距表（对照 `.specs/native-migration-inventory.md`）。
- **停止并交回前沿模型红线**：
  - **不要**擅自把配置写入权从 Quick 切给 Native、启用双向写回、改动 `scripts/afloat-ipc` 默认路由或停用 Quick 监护；完成差距盘点后交回前沿模型定交接状态机。

### 区域 3 · 独立锁屏与正式登录入口切换（M8 AC-17/18、M9 AC-19/20）

- **绝对禁止（硬红线）**：
  - 严禁运行 `lock-test.qml`（`AFLOAT_LOCK_SELFTEST=1`）；
  - 严禁修改日用启动入口（`qs -c afloat`、`~/.config/niri/binds.kdl`、`misc.kdl`、`Afloat/Native/mode`）或任何 PAM / systemd / 自启配置；
  - 严禁在当前会话中启动第二个实屏 `qs` 实例，严禁修改宿主机真实亮度、Wi-Fi、蓝牙、通知历史或 `~/.config/afloat/*`（所有实验均在隔离 `HOME` 与 `/tmp/afloat-niri.*` 中进行）。

---

## 6. 已踩坑位速查（避免重复排查）

1. **构建缺 `nlohmann/json.hpp`**：每次 `meson compile` 必须显式传 `CPATH` 和 `PKG_CONFIG_PATH`。
2. **全屏隐藏后顶栏指针无响应**：折叠/离开时只能调用 `BarScene::clearPointer()`，不能调 `forgetTargets()`（后者会清空 `hits` 且不标 `dirty`）。
3. **多屏 `NativeBridge.qml` 无限 SIGTERM 循环**：多屏能力守卫必须判断 `(!yielded || multiOutputCapable)`，绝不能用 `(!child.running || multiOutputCapable)`（子进程刚启动、未发 `hello:` 前会立即自杀）。
4. **`SettingsService` 键名陷阱**：`widgetSettings.activeWindow` 是驼峰而非 `"active-window"`；`brightness`/`battery`/`volume`/`network` 等实例级配置在 `widgetInstanceSettings["<id>:0"]` 下，统一通过 `SettingsService.widgetSettingsObject(id, instanceKey)` 读取并绑定 `widgetSettingsRevision` + `widgetInstanceSettings`。
5. **屏幕圆角门控**：`appearance.screenCornerRadius` 必须受 `appearance.screenRoundedCorners !== false` 门控。
6. **隔离测试污染真实用户目录**：`CalendarService.qml` 读取 `HOME + "/.config/afloat"`；任何涉及日历/世界时钟/天气的隔离脚本都必须把 `HOME` 重定向到 `$XDG_RUNTIME_DIR/fake-home` 并预先种子化空 `ticktick.json`（`[]`）与 `calendar-overrides.json`（`{}`），否则 `FileView` 会报缺文件错误导致 `check-shell.sh --all` 失败。
7. **`check-shell.sh --all` 误读宿主日志**：自定义 KWin / Wayland 脚手架必须使用 `/tmp/afloat-niri.XXXXXX/runtime` 且设置 `AFLOAT_ISOLATED_NIRI=1`，并要在被测 `afloat-session` 退出前执行 `check-shell.sh --all`。
