# Native bar fidelity against the Quick bar

> **状态**：已实现并完成隔离对比验收。用户实机对比发现 Native 顶栏与 Quick（`modules/bar` + `modules/lazerbar`）在风格和细节上差异明显。本包以同一份真实配置（复制用户 `settings.json` / `layout.json`）在隔离 Niri 中同条件实拍 Quick 与 Native，逐项对照 Quick 的 bar 组件实现，把 `native/bar.cpp` / `bar_state.*` 的尺寸、字体、配色、子部件和可选项补齐到与 Quick 一致；不改 Quick、不触碰真实配置与日用入口。

## 1. 对比结论（隔离同配置实拍 `lab-bar/runs/compare2`）

| 项 | Quick | Native（改前） | 处理 |
|---|---|---|---|
| 部件清单 | `ShippedWidgets.ids` 不含 `system-monitor`，layout 中的该项被静默忽略 | 支持并渲染 `system-monitor`（多出 CPU/RAM 块；窄宽下挤压右侧并出现 `…`） | 改为与 Quick 同表：忽略未随附的 `system-monitor`；`…` 溢出标记按 Quick 样式（42 槽、24px 字） |
| 顶栏副文字色调 | `barSubtitle = shade(textPrimary, .82)` | `muted`（`onSurfaceVariant`，偏暗） | 顶栏 `sub` 改为 `withAlpha(text, .82)` |
| ActiveWindow | 标题 12px Bold UI 字体、副行 11px；宽度 `min(内容+10, maxWidth)`；桌面标签取 `widgetSettings.activeWindow.desktopLabel`；副行取 `appId` 末段；图标 24px 白色 | 标题 14px SemiBold；宽度固定 `maxWidth`；桌面标签硬编码「桌面」；图标用 `sub` 着色偏暗；副行优先 app 标题 | 全部按 Quick 对齐（含测量宽度） |
| Workspaces | 空工作区格 42px（`barWidgetHeight`），带图标 `40+25×k`；数字徽标 `max(22, 宽+12)×24` | 空工作区 40px | 对齐 42 / 40+25k |
| Divider | 槽 4px，线 1.5×22、圆角 0.75，颜色 `barIcon × (instance.opacity/100)`（真实配置 14%） | 槽 18px，线 1×22，alpha 固定 0.32 | 对齐宽度、线宽、圆角、按实例 opacity |
| Tray | 折叠按钮 42px（chevron 24px, 不悬停 0.85）；bar 上只放 pinned 项（`tray.pinnedIds`，按 SNI Id/icon 推导），未 pinned 项进抽屉；槽 44px（42+2）、图标 24px | 直接平铺最多 5 项、槽 32px、图标 22px、chevron 21px；不认 pinnedIds | 对齐 pinned 语义、槽宽、图标/chevron 尺寸 |
| Notifications | 42px 方槽，bell 24px（dnd 时 0.4），未读点 5.5×5.5 居中排在铃铛右侧；宽 = max(42, 内容+10) | 38px，bell 21px，未读点 8×8 右上 | 对齐；未读计数+摘要双行文本暂未实现（见第 3 节） |
| Volume | 42px 方槽，SVG 24px，竖条 2.5×20 圆角 1.25、轨道 `barIcon×.16`，填充 accent | 23px 图标，竖条 3×20，轨道 `sub×.35` | 对齐 |
| Brightness | 42px 方槽，SVG 24px + 竖条 2.5×20 始终显示；轨道 `.16`，填充 `barSecondaryLevel`；transient 读数保持 2.4s | 仅字形 sun、无竖条；transient 1.8s，读数 13px | 对齐竖条/图标/颜色/时长；读数改 11px mono |
| Battery | SVG `battery-{0,25,50,75,100}` 24px + 3×24 电量条（充电/插电琥珀、低电 error、其余 accent）+ 双行读数（11px Bold mono 百分比 + 11px mono 状态/续航）；充电插电琥珀色 + 9px 闪电 | 字体 glyph + 单行 13px 百分比；无电量条/无双行/充电用绿色 | 对齐图标、电量条、双行读数、配色、续航格式（`CHG`/`FULL`/`AC`/`hm`/`h.h`/`d.d`/`BAT`/`—`） |
| Network | `showTraffic=true` 时：图标 24 + 3×24 信号条 + 双行速率（▲/▼ 三角 + 5 字符 mono，按 `2000ms` 采 `/proc/net/dev`）；`false` 时 42px 方槽图标 + 底部 26×3 信号条 | 仅 32px 图标，忽略 showTraffic、无信号条/无速率 | 对齐两种布局与速率采样/格式/颜色档位 |
| Bluetooth | 42px 方槽，图标 24 + 2.5×20 信号条；连接设备带电量时再加 2.5×20 电量条 + 双行读数（主行 11 Bold mono + 设备名 11 mono） | 24 图标 + 竖条 + 单行百分比文字；无设备名双行 | 对齐信号条/电量条/双行与 slot 宽度 |
| Clock | 16px Bold mono + 11px mono 日期（`barSubtitle`）；宽度 = max(时间, 日期)+10；日期/时间格式读取 `timeFormat` | 16px SemiBold、日期格式硬编码 `%Y.%m.%d`、宽度固定 80 | 对齐字重、格式解析、测量宽度 |
| Settings / Launcher | 42px / 36px 槽，图标均 24px（不悬停 0.85） | settings 36px/21px 图标 | 对齐 |
| Media | 封面 34px、竖进度条 3×34、标题 12 Bold / 副行 11、左距 8/间距 8/内边距 20；宽度 `max(minWidth, 内容+20)` | 封面 22/图标 18、进度条 3×(高-14)、标题 13/副行 10 | 对齐尺寸、字体与内边距 |
| Hover / Click | hover 面 42×(42−4) 位于 widget 内 y=2（全局 y=5），`hoverFill=#18FFFFFF`（≈9.4%）；点击洗白 800ms | 36px 高、y=6、12% 白 | 对齐尺寸与透明度 |
| SystemMonitor | Quick 无此部件（不在 ShippedWidgets） | 显示 CPU/RAM | 按 Quick 忽略 |

## 2. 实现约定

- 所有颜色绘制在 `native/bar.cpp` / `style.h` 内完成；不复制 Quick 交互逻辑（悬停弹层、滚动 marquee、拼接动画、圆环脉冲等留在后续包）。
- 真实配置中的 `widgetInstanceSettings` 只读取既有键：`divider:*.opacity`、`network:*.showTraffic`、`brightness:*.levelReadout`、`battery:*.showStateLabel`、`media:*.minWidth/showAudioSpectrum`、`activeWindow.desktopLabel`、`clock.timeFormat`、`tray.pinnedIds`。
- 不改 Quick 代码与真实配置桶；验证使用隔离 Niri + `lab-bar/lab.py` 同条件实拍 Quick/native 对比，并复跑既有 `candidate` / `managed` 回归确认无回退。

## 3. 本包不覆盖（记录为已知差异）

- 悬停打开弹层（Quick hover popup 与 hover intent；Native 仍点击打开）；`active-window`/`media` 的落字/滚动动画与悬浮完整标题；
- `notifications` 的未读计数+应用/摘要双行读数、点击中键 DND；
- `tray` 折叠/落图标动画与 drawer 全部交互细节；
- `media` 封面切换 crossfade、节拍光晕、频谱 wave 细节（频谱本体已有）；
- 逐项 `click flash` 峰值/曲线、RipplePulse 光环、启动/全屏进出场滑入动画、`seconds` 秒表盘、`showDateWhenSimplified`。


## 4. 验收记录

- [x] 同配置隔离实拍 Quick vs Native 改前/改后（`lab-bar/runs/compare2` / `compare6`）：左侧活动窗口、中心工作区指示条、右侧 divider / 亮度条 / 电池双行 / 网络速率 / 时钟日期逐项目检与 Quick 对齐；拼图 `docs/native-launcher/shell/bar-fidelity.png`。
- [x] 回归：`lab-m7` candidate 17/17；`lab-handoff managed` 18/18（gate rc=0、reject 0）；`compat` 6/6（gate rc=0、reject 0）。
- [x] 门禁：`meson compile`、`scripts/check-theme-tokens.sh`、`scripts/native-inventory.py | cmp`、`git diff --check` 均退出码 0。
- 待后续包：第 3 节列出的交互/动效项（悬停弹层、落字滚动、通知双行、托盘动画、媒体 crossfade/光环、click flash 曲线、滑入动画、秒表盘）。
