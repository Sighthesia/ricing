# M6 · 托管设置中心扩容（AC-13）

在托管单写入者架构下（Quick 仍唯一写 `settings.json`，Native 只发带版本意图），把设置中心从固定 3 页（外观 / 顶部栏 / 通知）扩到覆盖剩余设置域：`controls`、`power`、`media`、`tray`、`ui` 之外的 `widgetSettings.clock` / `widgetSettings.activeWindow` 与 `widgetInstanceSettings`（实例级配置统一走 `SettingsService.widgetSettingsObject`）。不新增独立配置状态，不切换写入权，不触碰日用入口与真实用户配置。

## 协议与兼容

- **能力协商**：新 Native 挂载后请求 `prefs:2`（旧版 `1a72bba6` 仍发 `prefs:1`）。`NativeBridge.qml` 按版本投影：
  - `prefs:1` → 仅返回旧 3 页、`sections` 长度 3、行 `group ∈ [0,2]`，旧二进制可原样解析；
  - `prefs:2` → 返回 8 页与完整行集，`icons[]` 与 `sections[]` 等长。
- **动态快照**：`AppIndex::Preferences.sections` / `icons` 改为 `std::vector<std::string>`；`apps.cpp::setPreferences` 校验 `sections` 为 1–16 个非空字符串、可选 `icons` 为等长安全文件名（`[a-z0-9-]+\.svg`），行 `group ∈ [0, sections.size())`，保留旧 `prefs:1` 的 3 页快照解析。
- **动态页面**：`native/preferences.cpp` 的 `sections[3]` 改为 `vector<Section>`；侧栏、图标、绘制、命中、键盘 `Ctrl+1..8`、滚动与边带命中全部按 `model.sections.size()` 遍历，不再硬编码 3 页或固定图标数组。
- **单写入者**：所有数值/开关/选择/字段编辑仍由 Native 发 `adjust:` / `edit:`，Quick 校验版本、可用性和值域后用 `SettingsService` / `WidgetSettingsRegistry` 写回并 `save()`；Native 不直接读写 `settings.json`。

## 页面与行

1. **外观**（既有）· **顶部栏**（既有）· **通知**（既有）逐项保持原有键、标题与联动。
2. **操控**（`control-center.svg`）：`controls.volumeStep`、`controls.brightnessStep`（1%–20% 步进 1%）。
3. **电源**（`power.svg`）：`power.lidScreenOff`（开关）、`power.chargeLimitPercent`（关闭或 60%–100% 步进 5）。
4. **媒体**（`music.svg`）：`media.pinnedSource`（文本，留空由最新播放器接管）、媒体组件实例 `media:0.minWidth`（滑块）。
5. **托盘**（`layout.svg`）：`tray.pinnedIds`（字段编辑，界面以逗号展示、写入保持换行分隔的规范形式，空串清空）。
6. **组件**（`widget-add.svg`）：
   - `widgetSettings.clock`：`showDate`、`timeFormat`（字段，含 `ss` 显示秒）、`showDateWhenSimplified`（`showDate=false` 时禁用并显示原因）；
   - `widgetSettings.activeWindow`：`showIcon`、`maxTitleWidth`、`maxWidth`、`desktopLabel`（驼峰键，统一走 `widgetSettingsObject`）；
   - `widgetInstanceSettings` 实例级行：`brightness:0.levelReadout`、`volume:0.deviceReadout`、`network:0.showTraffic`、`battery:0.showStateLabel`、`system-monitor:0.{showCpu,showMemory,showNetwork,showLoad}`、`divider:0.{color,opacity}`，读取使用 `widgetSettingsObject`，写入使用 `setWidgetInstanceSettingValue`（或字段默认值重置）。

## 验收条件

- [x] S1 **动态重构**：`native/apps.h/.cpp`、`native/preferences.cpp` 去掉 `sections[3]`/固定图标/固定 3 组与 `Ctrl+1..3` 限制；旧版 `prefs:1` 仍只收到 3 页快照。
- [x] S2 **新页实拍与交互**：隔离 Niri 实拍 8 页侧栏、页面切换（点击及 `Ctrl+1..8`）、各行渲染、选择菜单、滑块、开关、文本编辑、搜索过滤、禁用原因与恢复、重置按钮。
- [x] S3 **实际效果与回读**：逐页改值后观察实际服务/顶栏变化（如 `widgetSettings.clock.showDate`、`timeFormat`、`activeWindow.maxWidth`、`brightness:0.levelReadout` 即时通过 `bar-layout` 刷新原生顶栏；`power.lidScreenOff` 即时反映到 `LidService`；`media.pinnedSource` 写入后服务读取），退出重开后从 `settings.json` 回读，`Ctrl+4` 回退 Quick 仍可用。
- [x] S4 **门禁与旧版**：`scripts/check-shell.sh --all` 退出码 0；`scripts/check-theme-tokens.sh` 与 `python3 scripts/native-inventory.py | cmp - .specs/native-migration-inventory.md` 通过；旧版 `1a72bba6` 二进制在同隔离路径下正常启动、设置页仍为 3 页且零报错。
- [x] S5 **边界**：仅修改本仓库源码、`.specs` 与隔离证据；不触碰 `qs -c afloat`、`binds.kdl`、`misc.kdl`、`Afloat/Native/mode`、`lock-test.qml`、真实 `~/.config/afloat/*` 或宿主机硬件。


## 验收记录

- 实拍与日志：[docs/native-launcher/preferences/expansion/README.md](../docs/native-launcher/preferences/expansion/README.md)。
- S1：`Preferences.sections/icons` 已为 `std::vector`，`preferences.cpp` 侧栏/图标/绘制/命中/键盘 `Ctrl+1..8` 全部按 `sections.size()` 遍历；握手 `prefs:1` 仍投影 3 页且旧版 `1a72bba6` 隔离运行保持 3 页并可交互。
- S2：8 页实拍见 `pages-contact.png`；搜索、禁用原因、下拉、滑块、开关、文本编辑、重置与滚动均由 `preferences_hit/adjust/text/menu` trace 与 [settings-after-restart.json](../docs/native-launcher/preferences/expansion/settings-after-restart.json) 核对。
- S3：`showDate=false` 单行时钟、`HH:mm:ss` 逐秒顶栏、`brightness:0.levelReadout=always` 顶栏 31% 即时生效；`desktopLabel/timeFormat/brightness:0.levelReadout` 重启回读；`Ctrl+4` 交给 Quick 设置并可重开 Native。
- S4：`check-shell.sh --all` 退出码 0；`check-theme-tokens.sh` 退出码 0；`native-inventory.py` 与 `.specs/native-migration-inventory.md` 一致；旧版 `1a72bba6` 回归退出码 0。
- S5：仅修改本仓库源码、`.specs` 与 `docs/native-launcher/preferences/expansion/`；未触碰日用入口、真实配置或硬件。
