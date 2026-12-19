# Native 顶栏与 Quick 风格对齐（对比检查）

同一份真实配置、同一隔离 Niri（1280×800，私有 PipeWire / WirePlumber / 托盘夹具，镜像用户 `~/.config/fontconfig`），分别启动 Quick（`qs -c afloat`）与 Native（`afloat-native --shell`）实拍对比。证据拼图：`bar-fidelity.png`；原始实拍在任务目录 `lab-bar/runs/{compare2,compare6}`，不在版本库内。

## 发现并修复的差异

| 项 | Quick | Native（改前） | 改后 |
|---|---|---|---|
| 部件清单 | `ShippedWidgets` 不含 `system-monitor`，layout 中该项被忽略 | 渲染 `system-monitor`（CPU/RAM），窄宽下多出 `…` 并挤压右侧 | 与 Quick 同表忽略该项；`…` 标记改为 42px 槽、24px 字 |
| 顶栏副文字 | `barSubtitle = textPrimary × 0.82` | `onSurfaceVariant`，偏暗 | 改为 `text × 0.82` |
| ActiveWindow | 标题 12px Bold、副行 11px；宽度随内容（≤ `maxWidth`）；桌面标签读 `widgetSettings.activeWindow.desktopLabel`（真实配置为 `Desktop`）；副行取 `appId` 末段；图标 24px 白色 | 标题 14px SemiBold、宽度固定 240；硬编码「桌面」；图标用 muted 着色 | 字号/粗细/宽度测量/桌面标签/副行/图标着色全部对齐 |
| Workspaces | 空工作区格 42px，带图标 `40+25×k`；活动工作区无聚焦图标时数字下方有指示条 | 空工作区 40px；桌面状态下无指示条 | 格宽与 26×3 指示条对齐 |
| Divider | 4px 槽，1.5×22 圆角 0.75，`barIcon × instance.opacity/100`（真实配置 14%） | 18px 槽、1×22、alpha 0.32 | 槽宽/线宽/圆角/按 `divider:*` opacity 对齐 |
| Tray | 折叠按钮 42px（chevron 24px / 0.85）；只平铺 `tray.pinnedIds` 命中的项（SNI `Id` 或 icon 名推导），未 pinned 进抽屉；槽 44px、图标 24px | 直接平铺最多 5 项、32px 槽、22px 图标、21px chevron，不认 pinnedIds | 对齐 pinned 语义与尺寸（`tray.h` 增 SNI `Id` 字段） |
| Notifications | 42px 槽，bell 24px（DND 0.4 / 正常 0.92），未读点 5.5×5.5 排在铃铛右侧 | 38px、bell 21px、未读点 8×8 右上 | 对齐；未读双行摘要文本仍为后续项 |
| Volume | 42px 槽，SVG 24px，竖条 2.5×20 圆角 1.25、轨道 `barIcon×0.16`、填充 accent | 23px 图标、3×20 竖条、轨道 `sub×0.35` | 对齐 |
| Brightness | 42px 槽，SVG 24px + 竖条 2.5×20 常显；轨道 `.16`、填充 `barSecondaryLevel`；读数 11px mono（百分比 + 设备名）、transient 2.4s | 字体 sun、无竖条、无 SVG、transient 1.8s | 对齐图标/竖条/颜色/读数/时长 |
| Battery | 图标 `battery-{0,25,50,75,100}` 24px + 3×24 电量条（充电/插电琥珀、低电 error、其余 accent）+ 双行 11px mono（百分比 + `CHG`/`FULL`/`AC`/时长/`BAT`/`—`）+ 9px 闪电 | 字体 glyph、单行 13px、无电量条/双行、充电绿色 | 对齐图标/电量条/双行文案/续航格式/配色/闪电 |
| Network | `showTraffic=true`：图标 24 + 3×24 信号条 + 双行速率（8px 实心三角 + 5 字符 mono，2000ms 读 `/proc/net/dev`）；`false`：42px 槽图标 + 底部 26×3 信号条 | 32px 图标，忽略 `showTraffic`，无信号条/速率 | 两种布局与速率采样/格式/颜色档位对齐 |
| Bluetooth | 42px 槽：图标 24 + 2.5×20 信号条；连接设备有电量时追加 2.5×20 电量条 + 双行（11px Bold mono 百分比 + 设备名 11px mono） | 24 图标 + 竖条 + 单行 12px 百分比 | 对齐信号条/电量条/双行与槽宽 |
| Clock | 16px Bold mono + 11px mono 日期（`barSubtitle`）；宽度 `max(时间, 日期)+10`、右对齐；日期/时间读 `timeFormat`（`yyyy.MM.dd|HH:mm`） | 16px SemiBold、硬编码 `%Y.%m.%d`、固定 80 宽居中 | 对齐字重/格式解析/宽度/右对齐 |
| Settings / Launcher | 42px / 36px 槽，图标 24px（0.85 不悬停） | settings 36px / 21px 图标 | 对齐 |
| Media | 封面 34px（无封面时 24px 图标）、竖进度 3×34、标题 12 Bold / 副行 11、内容 `8+34+8+3+8`、内边距 20 | 封面 22、进度 3×(高−14)、标题 13 / 副行 10 | 对齐尺寸/字体/内边距，频谱带改贴文本列 |
| Hover / Click | hover 面 42×(42−4) 居中（全局 y=5），`hoverFill=#18FFFFFF`（9.4%） | 36px、y=6、12% 白 | 对齐 |
| 状态采样 | 网络速率仅在 `showTraffic` 时读 `/proc/net/dev` | 无速率 | `StatusSource` 增加 2s 计数采样；格式化变化触发重排 |

## 验证

- 隔离同配置实拍：`lab-bar/runs/compare6`（Quick vs Native 改后，改前 `compare2`），逐张目检左侧 / 中心 / 右侧 4× 细节；改后与 Quick 在活动窗口、工作区指示条、divider、亮度条、网络速率、时钟与分隔布局上一致。
- 回归：`lab-m7` candidate **17/17**（`candidate-parity4`）；托管 Quick `lab-handoff managed` **18/18**（`managed-parity`，gate rc=0、reject 0）；旧版 `1a72bba6` compat **6/6**（`compat-parity`，gate rc=0、reject 0）。
- 门禁：`meson compile`、`scripts/check-theme-tokens.sh`、`scripts/native-inventory.py | cmp`、`git diff --check` 全部退出码 0；候选日志无 `ERROR` / `failed` / `reject`。

## 环境差异与未覆盖项

- 隔离环境没有 UPower / NetworkManager / BlueZ：Quick 的电池与网络显示 `--%` / 占位，Native 走自身 sysfs 后端显示 `93% AC` 与 wifi；样式结构已逐项按 Quick 源码对齐，真实会话中 Quick 会显示同样两行电池与速率。
- 字体在两边的差异由用户 `fontconfig` 决定；对比时已把 `~/.config/fontconfig` 镜像进隔离 HOME，因此时钟/日期/副行字重一致。
- 未覆盖（记录在 `.specs/native-bar-fidelity.md` 第 3 节）：悬停即开弹层与 hover intent、活动窗口/媒体落字滚动动画、通知未读计数+摘要双行、托盘折叠/落图标动画与 drawer 细节、媒体封面 crossfade / 节拍光晕 / 频谱 wave、逐项 click flash 曲线与 RipplePulse、启动/全屏滑入动画、秒表盘与 `showDateWhenSimplified`。
