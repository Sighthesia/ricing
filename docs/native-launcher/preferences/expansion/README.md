# 设置中心扩容（M6 / AC-13）验收证据

规格：[native-settings-expansion.md](../../../../.specs/native-settings-expansion.md) · 入口说明：[../README.md](../README.md)

在私有 Niri/Xvfb（1280×800，逻辑 1×）、私有 D-Bus 与空配置桶内执行，不触碰真实 `~/.config/afloat`、`qs -c afloat` 或硬件。Native 端以 repo 内 `afloat-native` 与 stderr trace 包装器启动，Quick 宿主沿用同一隔离会话；旧版二进制取 `artifacts/launcher-1a72bba6/afloat-native`。

## 证据索引

- [pages-contact.png](pages-contact.png)：8 页侧栏与页面实拍（外观、顶部栏、通知、操控、电源、媒体、托盘、组件），侧栏动态 8 项、每页图标/标题正确。
- [widgets-scrolled.png](widgets-scrolled.png)：组件页滚动后的实例级行（亮度/音量读数、流量、电池状态、系统监视器、分隔线颜色与不透明度），文案与控件正常。
- [widgets-disabled-reason.png](widgets-disabled-reason.png)：关闭 `clock.showDate` 后 `showDateWhenSimplified` 变灰并显示原因；重置按钮出现。
- [search-filter.png](search-filter.png)：搜索 `clock` 只保留匹配节与行；Esc 清空后回到列表顶部。
- [dropdown-menu.png](dropdown-menu.png)：`brightness:0.levelReadout` 选择菜单（变化时短暂显示 / 始终显示 / 不显示）。
- [tray-normalized-text.png](tray-normalized-text.png)：托盘字段输入 `Quartz Lab, Player`，以逗号展示，写回 `tray.pinnedIds` 为 `Quartz Lab\nPlayer`；重置按钮在行右侧。
- [bar-states.png](bar-states.png)：自上而下依次为 `showDate=false`（时钟单行无日期）、`timeFormat=HH:mm:ss` 连续两帧（20:56:23 → 20:56:25）、`brightness:0.levelReadout=always`（顶栏出现太阳与 31%）、重启后桌面、桌面标签保存后的桌面。
- [restarted-widgets.png](restarted-widgets.png)：重启会话后从 `settings.json` 回读 `timeFormat=HH:mm`、`desktopLabel=Workbench`、`brightness:0.levelReadout=always`，变更行保留重置按钮。
- [settings-after-restart.json](settings-after-restart.json)：重启后私有配置快照，确认 `controls` / `power` / `media` / `tray` / `widgetSettings` / `widgetInstanceSettings` 字段与回读一致。
- [ctrl4-quick-settings.png](ctrl4-quick-settings.png)：Native 设置内按 `Ctrl+4` 撤下原生层并交给 Quick 设置（Quick 3 页侧栏完整加载）；再次通过 `scripts/afloat-ipc native preferences` 关闭 Quick 后可重新打开 Native 设置（[native-reopened.png](native-reopened.png)）。
- [old-binary-3-pages.png](old-binary-3-pages.png)：旧版 `1a72bba6` 二进制在同一宿主下仍只请求 `prefs:1`，侧栏保持 3 页并可切换；通知页开关仍能写回（`notifications.dnd=true`）。
- [gate.txt](gate.txt) / [old-gate.txt](old-gate.txt)：对应隔离会话存活时的 `scripts/check-shell.sh --all` 输出（退出码 0）。
- [native-trace-excerpt.log](native-trace-excerpt.log)：`preferences_hit` / `preferences_adjust` / `preferences_text` / `preferences_menu` 与开关事件摘录。

## 交互与写入核对

| 操作 | 宿主写回结果 |
|---|---|
| 操控页 `volumeStep` 滑块拖动并重置 | `controls.volumeStep` 0.05 → 0.11 → 0.05 |
| 组件页 `clock.showDate` 开关两次 | `false` → `true`；关闭时顶栏时钟立即变单行 |
| 组件页 `clock.timeFormat` 编辑 `HH:mm:ss` 并重置 | 顶栏立即显示秒并逐秒刷新；重置回 `yyyy.MM.dd\|HH:mm` |
| 组件页 `activeWindow.desktopLabel` 改为 `Workbench` | 保存并在重启后回读 |
| 组件页 `brightness:0.levelReadout` 选择 `always` | 顶栏立即出现亮度读数（31%），重启后保留 |
| 媒体页 `media.pinnedSource` 输入 `netease` 并重置 | `netease` → `""` |
| 托盘页 `tray.pinnedIds` 输入 `Quartz Lab, Player` 并重置 | `Quartz Lab\nPlayer` → `""` |
| 电源页 `power.lidScreenOff` 开关并重置 | `false` → `true` |
| 组件页 `showDate=false` 时 `showDateWhenSimplified` | 行 `enabled=false`，显示“开启「显示日期」后可用”，不可点击 |

门禁：`scripts/check-theme-tokens.sh` 退出码 0；`python3 scripts/native-inventory.py | cmp - .specs/native-migration-inventory.md` 一致；旧版 `1a72bba6` 隔离回归 `check-shell.sh --all` 退出码 0。

## 已知边界

- `settings.json` 仍只由 Quick 侧 `SettingsService` / `WidgetSettingsRegistry` 写入；Native 只发 `adjust:` / `edit:`。托盘 `pinnedIds` 走 `SettingsService.setTrayPinnedIds()` 维护 `traySettingsRevision` 与规范化换行格式，避免直接访问未暴露的 adapter 对象。
- 原生顶栏（`native/bar_state.cpp`）消费 `showDate`、`timeFormat` 的 `ss` 秒标志、`activeWindow.showIcon/maxWidth`、实例级 `levelReadout` 等字段；`timeFormat` 的完整日期/时间排版与 `desktopLabel` 仍由 Quick 顶栏渲染，原生顶栏保持 Niri 窗口标题与固定日期行。
- 本证据只覆盖单屏、简体中文、隔离桩；未验证真实输入法组字、多屏与硬件后端的动态变化。
