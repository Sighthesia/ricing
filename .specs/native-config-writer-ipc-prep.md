# 区域 2 预研 · 配置单写入者切换与脱离 Quick 独立会话收口（AC-14 后半、AC-15 / AC-16）

> **状态**：只读盘点与私有目录演练，**未切换写入权、未启用双向写回、未改 `scripts/afloat-ipc` 默认路由、未停用 Quick 监护、未触碰 `~/.config/afloat/*` 或用户真实配置桶**。本文是 [neon-deepseek-handoff.md](neon-deepseek-handoff.md) 第 5 节「区域 2」的差距盘点，交接状态机留给前沿模型定义。

## 1. 配置桶与只读事实

- **桶解析（`native/config_snapshot.cpp`）**：`stateDir()` 优先用 `AFLOAT_STATE_DIR`；否则取 `g_get_user_config_dir()/quickshell/afloat/shell.qml`（注册入口路径，不解析软链、不看工作目录），对它取 `MD5`（`g_compute_checksum_for_string(G_CHECKSUM_MD5, path, -1)`），落在 `g_get_user_state_dir()/quickshell/by-shell/<md5>`。
- 同一入口路径稳定对应同一桶；**工作树路径会生成不同桶**。本次私有演练中：
  - 已注册入口 `/tmp/m2lab/prep/run/config/quickshell/afloat/shell.qml` → `b122bed71edfa101905ffd08d1a881b0`
  - 工作树路径 → `48e4e710e2338833e4a9e196bedb3066`
- `native/launch_history.cpp` 也以同一入口路径的 MD5 定位 cache 桶。未来任何新写入者必须复用这一解析，不得用 `realpath`/工作树路径/当前目录。
- `scripts/afloat-session` 仍要求 checkout 的 `shell.qml` 与 `~/.config/quickshell/afloat/shell.qml` 通过 `-ef` 判定为同一文件，并拒绝在 `qs ipc -c afloat show` 可响应时再启动；默认 `exec qs -c afloat`。这保证了 `qs -c afloat` 与桶键稳定一致，**本次未修改**。

## 2. 私有目录往返保真演练

### 2.1 演练脚本与证据

- 脚本：`/tmp/m2lab/roundtrip_drill.py`（仅写入 `AFLOAT_DRILL_ROOT`，默认 `/tmp/m2lab/prep/run`；非仓库产品代码、非自动化测试套件）。JSON 使用有序对象解析/序列化，`merge_write(path, mutate, fail_before_replace=False)` 为参考合并写回实现。
- 结果：**24/24 通过**，报告 `/tmp/m2lab/prep/drill-report.json`。
- 通过项（按组）：
  - 桶键：`bucket_is_md5_of_registered_entry`、`worktree_path_would_select_other_bucket`。
  - settings 备份/合并：`settings_backup_exact_bytes`、`settings_backup_versioned`、`settings_backup_version_increments`、`settings_known_field_updated`、`settings_top_level_key_order_preserved`、`settings_nested_key_order_preserved`、`settings_unknown_top_preserved`、`settings_unknown_nested_preserved`、`settings_unknown_bar_key_preserved`、`settings_unknown_instance_preserved`、`settings_big_int_exact`、`settings_no_temp_files_left`、`settings_reload_parseable`。
  - layout 合并：`layout_array_order_and_duplicates_preserved`、`layout_known_field_updated`、`layout_unknown_field_preserved`、`layout_legacy_sections_preserved`、`layout_unknown_top_preserved`、`layout_duplicate_instance_entries_untouched`、`legacy_layout_arrays_and_unknown_preserved`。
  - 原子性故障：`atomic_failure_target_unchanged`、`atomic_failure_no_temp_left`。
- 夹具覆盖：
  - `settings.json`：`bar / appearance / notifications / controls / power / media / tray / ui / widgetSettings / widgetInstanceSettings` 十个域 + 未知顶层 `unknownTopLevel`、未知嵌套 key、超出 64 位精度的大整数 `1234567890123456789`、未知实例 `unknown:9`。
  - `layout.json`：`clock:0`、重复 `instanceKey` 的 `clock:1`（其中一条 disabled）、`workspaces:0`、`media:0`、未知 `legacy:0`、未知字段 `unknownWidgetField` / `legacySections` / `unknownTopLevel` / `legacyTopKey`。
  - 旧版 layout：`left / center / right` 三数组 + 重复 key + 未知 key。

### 2.2 参考合并写回契约

演练验证的可实现顺序（**只是未来实现参考，当前未接入产品**）：

1. 读取原文件原始字节并按有序 JSON 对象解析，保留对象 key 顺序与数组顺序；数字不得经浮点重编码（大整数保真）。
2. 在内存中只变更目标已知字段，不改未知 key、不重排、不去重/不移动重复 `instanceKey`。
3. 写前备份：把**原文件的精确字节**写入同桶 `backups/<name>.vNNNN.bak`（0600，版本号递增，`fsync` 文件与目录）。
4. 同目录 `mkstemp` 写临时文件（0600，保留原文件权限位），`write` 后 `fsync`；`rename`/`os.replace` 原子覆盖目标；再 `fsync` 父目录。
5. 失败路径清理临时文件，目标文件保持原字节；演练的 `atomic_failure_target_unchanged` / `atomic_failure_no_temp_left` 已验证。

> 尚需前沿模型定的生产细节：备份保留数量/清理策略、跨进程互斥锁与崩溃恢复、schema/版本迁移、临时文件命名与安全审计、备份失败是否阻断写入、只读文件系统/权限拒绝的用户反馈。

## 3. Native 现有读写与字段覆盖率

### 3.1 Native 当前能力

- `ConfigSnapshot::read()`：用 `nlohmann::ordered_json` 只读 `settings.json` / `layout.json` / `launcher.json`，状态 `Missing / Loaded / Invalid`；非对象/解析失败向 stderr 打 `config: cannot read <name> as a JSON object`。
- `--inspect-config`：输出 schema 1 摘要（状态、存在的 10 个域、`extraSettingsKeys`、`railExpanded`、`height/edge/margin/sections/unsupported/layoutValid`），不打印原始值/路径/标识；退出码 `valid && layoutValid && !unsupported` 时为 0，否则 1。
- `--stage-config <dest>`：离线快照复制，不是写回用户桶。用 `mkdtemp` 建私有目录（0700），原字节复制存在的 `settings.json` / `layout.json` / `launcher.json`（每文件 0600），逐个再解析校验为 `Loaded`，`renameat2(..., RENAME_NOREPLACE)` 原子发布，失败清理临时目录；目标已存在/符号链接直接拒绝。不重编码、不排序、不丢未知字段。
- **Native 没有任何 settings/layout/launcher 写入代码**；没有写备份、写锁、原子替换路径，也没有外部主题/Niri 配置输出器。

### 3.2 私有桶实测结果

- 在私有桶执行 `afloat-native --inspect-config`（rc=1，stderr `bar: 1 unsupported enabled widget(s)`）：
  ```json
  {"schema":1,"settings":"loaded","layout":"loaded","launcher":"loaded","domains":["bar","appearance","notifications","controls","power","media","tray","ui","widgetSettings","widgetInstanceSettings"],"extraSettingsKeys":1,"railExpanded":false,"height":52,"edge":"bottom","margin":6,"sections":[["clock","media","clock"],["workspaces"],[]],"unsupported":1,"layoutValid":true}
  ```
  说明：三个文件都可解析；10 域存在；`extraSettingsKeys=1` 来自未知顶层 key；重复 `clock` 保留（`[["clock","media","clock"],...]`）；未知 `legacy:0` 计入 `unsupported=1` 故 rc=1。证据：`/tmp/m2lab/prep/inspect.json`。
- `afloat-native --stage-config /tmp/m2lab/prep/staged/copy`（rc=0，输出 `staged 3 configuration files`）：`staged/copy/{settings,layout,launcher}.json` 的 SHA-256 与源桶逐一相同；`sha256sum -c /tmp/m2lab/prep/before-hashes.txt` 全部成功；源桶文件未改动。证据：`/tmp/m2lab/prep/stage.txt`、`/tmp/m2lab/prep/before-hashes.txt`、`/tmp/m2lab/prep/staged/copy/`。

### 3.3 `SettingsService.qml` 字段与 native 消费差

`services/SettingsService.qml` 的 `JsonAdapter` 有 **73 个叶字段 = 72 个固定类型字段 + `widgetInstanceSettings` 自由映射**。统计脚本 `/tmp/m2lab/coverage.py`；native 消费以 `native/bar_state.cpp` 为唯一配置投影入口核对：

| 域 | 固定叶字段数 | native 已消费 | 未消费 |
| --- | ---: | --- | --- |
| `bar` | 6 | `height`、`position`、`floating`、`floatingMargin`（仅 floating 时 0–24）、`autoHideFullscreen`（5） | `cornerRadius` |
| `appearance` | 44 | `colorScheme`（仅判断 `light`/`auto`）、`autoSunrise`、`autoSunset`、`flashGlowEnabled`、`panelOpacity`（0.35–1）、`screenRoundedCorners`、`screenCornerRadius`（后两项决定 bar 圆角，0–64）（7） | 其余 37：`language`、`wallpaperPath/Mode`、`colorSchemeAutoMode`、`autoCity/Latitude/Longitude`、`themeScheme`、`presetScheme`、`syncAppThemes`、`syncSystemTheme`、`terminalClearText`、`cornerRadius`、`enableBlur`、`blurPasses/Offset/Noise/Saturation/SurfaceOpacity`、`glassHighlightWidth/Intensity`、`glassGlowWidth/Intensity`、`glassThemeAdaptive`、`themeAdaptation`、`ripplePulseEnabled`、`transientMediaCover`、`fontDefault/Fixed/DefaultScale/FixedScale`、`windowHintMode`、`overviewBackground/Solid/Blur/Tint`、`lockClockAutoPlacement` |
| `notifications` | 6 | 全部：`maxVisible`（1–12）、`timeoutLow`、`timeout`、`timeoutCritical`、`position`、`dnd`（6） | 无 |
| `controls` | 2 | 全部：`volumeStep`（百分比整数 1–50）、`brightnessStep`（1–25）（2） | 无 |
| `power` | 2 | 无 | `lidScreenOff`、`chargeLimitPercent` |
| `media` | 1 | 无 | `pinnedSource` |
| `tray` | 1 | 无 | `pinnedIds` |
| `ui` | 3 | 无 | `settingsSidebarExpanded`、`notificationCenterSidebarExpanded`、`sidebarSectionLayoutJson` |
| `widgetSettings` | 7 | `clock.timeFormat`（仅看是否含 `ss`）、`clock.showDate`、`activeWindow.showIcon`（兼容旧 `active-window`）、`activeWindow.maxWidth`（120–480）（4） | `clock.showDateWhenSimplified`、`activeWindow.maxTitleWidth`、`activeWindow.desktopLabel` |
| `widgetInstanceSettings` | 自由映射 | `battery:0.showStateLabel`（回退 `widgetSettings.battery`）、`brightness:0.levelReadout`（回退 `widgetSettings.brightness`） | 其他实例键及未知实例 |
| **合计** | **72 固定 + 自由映射** | **24 固定叶 + 2 实例键** | **48 固定叶 + 其余实例键** |

- 其他实际消费：`layout.json` 投影后的布局（见 3.4），`launcher.json` 的 `railExpanded`（缺失/非 bool 默认 `true`）。
- `SettingsService.qml` 现状：`settingsFile = Quickshell.statePath("settings.json")`、`layoutFile = "layout.json"` 均 `watchChanges: true`，`onFileChanged: reload()`，`onAdapterUpdated` 经 500 ms debounce 后 `writeAdapter()`；`LauncherService.railStateFile = "launcher.json"` 为 `watchChanges: false`，写入整个 `JSON.stringify({ railExpanded })`。**Quick 当前是唯一写入者且启用了文件监听**，切换到 native 写入前必须先停用/隔离这条回环链路；本次未改。

### 3.4 `layout.json` 投影规则（`native/bar_state.cpp`）

- 模型：`layoutModel` 必须为对象；若含 `version` 且 != 1 → `layoutValid=false`。有 `widgets` 数组时读取之；否则读取旧版 `left/center/right` 三数组；两者都为空时使用默认三区 `[{launcher, active-window, media}, {workspaces}, {tray, volume, brightness, notifications, settings, clock}]`。
- 条目：非对象置 `layoutValid=false`；`enabled:false` 跳过；旧 ID `dynamic-island-dock-zone / DynamicIslandDockZone / placeholder / widget-picker-button` 或 `source` 含 `DynamicIslandDockZone` 映射为 `clock`；不在 native 15 个支持 ID（含 `system-monitor`）内的 enabled 项计入 `unsupported` 并跳过；缺 `section` 归 `center`；缺 `instanceKey` 用 `id:index`；按 `(order, key)` 稳定排序。
- **重复 `instanceKey` 条目全部保留**（可出现在 `sections` 两次）；投影不改源 JSON。
- 托管模式 `BarSettings::load(true)` 在 `!snapshot.valid() || !layoutValid || unsupported` 时抛 `"unsupported desktop configuration; leaving the Quick bar in place"`；独立 `--shell` 不抛但 stderr 输出 `bar: %u unsupported enabled widget(s)`。

## 4. IPC 差距表（10 目标 / 41 方法）

### 4.1 当前路由事实

- `scripts/afloat-ipc`（27 行）：`< 2` 个参数退出 64；`AFLOAT_IPC_BACKEND` 默认 `quick` → `exec qs ipc -c afloat call "$@"`；仅显式 `native` 且 `AFLOAT_NATIVE` 为绝对路径时 `exec "${AFLOAT_NATIVE%/*}/afloat-native-ipc" "$@"`；其他后端值/相对路径报错 64。不解析方法参数；多余参数会继续传给客户端。
- `native/ipc_client.cpp`：严格 `argc == 3`（TARGET METHOD，**v1 无参数**），空白 token 拒绝；包体 `v1 <pid> <target> <method>` ≤ 256 字节；Unix `SOCK_DGRAM` + autobind + connect；2 s 等回执；退出码 `69` 不可用、`74` send 失败、`75` 超时（`outcome unknown, not retrying`）、`76` 协议/错误回执、`64` 用法。`ok <payload>` 打到 stdout。
- `native/ipc_protocol.h`：socket `$XDG_RUNTIME_DIR/afloat-native.sock`；v1 路由白名单仅 8 条：`launcher toggle/openClipboard/openShortcuts`、`island toggle/open/close/openClipboard/openShortcuts`；另支持查询 `native status`（返回 `ok desktop` 或 `ok launcher`，按 `barHost` 是否存在）与 `native capabilities`（`ok v1 native.status native.capabilities`，非托管时追加 8 条路由）；未命中白名单返回 `error unsupported`；托管模式对白名单路由返回 `error managed-by-quick`。带空格参数的方法名不会命中白名单。
- `native/main.cpp`：`Endpoint` 用 `<sock>.lock` 上 `flock` 保证单实例；同时兼容旧式无空格裸 datagram（返回裸命令走既有分发）与 v1 带地址回执。`launcherCommands = {open, close, toggle, openClipboard, openShortcuts}`；`serviceCommands = {notifications, dnd, media, previous, next, playPause, volume, toggleSinkMute, toggleSourceMute, stepVolumeUp, stepVolumeDown}`。CLI 支持 `afloat-native [--shell|--managed-launcher|--managed-shell|--stage-config <dest>|--inspect-config|warm]`，以及 `afloat-native <target> <cmd>` 只把 launcher/island → launcherCommands、MediaService/VolumeService → serviceCommands 映射为裸命令发送，不传目标/参数；`afloat-native-ipc` 才走 v1 白名单。

### 4.2 41 方法差距

状态含义：**有** = 独立 native IPC 可调用且语义对应；**部分** = 仅裸命令/托管 stdin 桥或语义不等价；**缺** = 无对应独立 IPC；所有带 `: real/bool/string` 参数的方法目前都因 v1 无参数支持而不能按签名调用。

| 目标 | 清单方法 | 现状 | 缺口/说明 |
| --- | --- | --- | --- |
| BrightnessService | `setBrightness(delta:real):void`；`stepBrightnessUp`；`stepBrightnessDown` | 0/3 缺 | 无 brightness IPC 命令；独立设备后端 `Devices` 仅由 UI/设备面板驱动，未暴露 IPC。 |
| LidService | `setLidScreenOff(enabled:bool):void`；`lidScreenOff():bool` | 0/2 缺 | 同上，且布尔参数/返回值 v1 无封装。 |
| MediaService | `playPause`；`previous`；`next`；`debugState():string` | 3/4：前三个**部分**（裸 serviceCommands）；`debugState` 缺 | 裸命令需经 `afloat-native MediaService <cmd>`/`afloat-native <cmd>` 到达 barHost；`afloat-native-ipc MediaService playPause` 被 v1 白名单拒绝；无 debugState。 |
| VolumeService | `setSinkVolume(volume:real):void`；`stepVolumeUp`；`stepVolumeDown`；`toggleSinkMute`；`toggleSourceMute` | 4/5：除 `setSinkVolume` 外**部分**（裸 serviceCommands） | `setSinkVolume(real)` 需要参数通道，缺失；其余无 v1 路由，且 `target cmd` 会丢弃目标只发裸命令。 |
| debugFullscreenBar | `state():void` | 0/1 缺 | 托管桥有 `bar-fullscreen:` 作为输入状态，但没有可查询的 IPC 目标/方法。 |
| island | `toggle`；`open`；`close`；`openClipboard`；`openShortcuts` | 5/5 **有**（v1 路由） | 托管模式返回 `error managed-by-quick`；方法均为无参 void，可经 `afloat-native-ipc island <method>`。 |
| launcher | `classic`；`toggle`；`openClipboard`；`openShortcuts`；`chrome`；`iconStats` | 3/6：`toggle/openClipboard/openShortcuts` **有**；`classic/chrome/iconStats` 缺 | 无 classic/chrome/iconStats 命令。 |
| lock | `lock`；`unlock`；`isLocked():bool` | 0/3 缺 | native 无锁屏实现、无 `lock` 目标；且 `unlock` 不能做成免认证放行（见区域 3）。 |
| native | `preferences`；`stop`；`start`；`status():string` | 1/4：`status` **有**（dispatch 查询）；其余缺/仅托管桥 | `native status` 返回 `ok desktop`/`ok launcher`；`preferences` 只在 `--managed-shell` stdin 桥出现，非 v1 IPC；`start/stop` 无方法（仅有裸 `quit` 令运行实例退出，语义不等价）。另有额外 `native capabilities`，不在 41 方法清单内。 |
| settings | `toggle`；`debugHover(enabled:string)`；`lastHover`；`snapshotHover`；`debugSurface(mode:string)`；`openHoverDebug(screenName:string)`；`debugCategory(category:string)`；`maskOverride(mode:string)` | 0/8 缺 | 无 `settings` 目标；debug 方法带参，v1 当前无参数编码。 |
| **合计** | **41** | **16/41 有或部分（其中 8 条 v1 路由 + 8 条裸命令面）；25 缺** | 另 `native capabilities` 不属于原 41 方法。 |

### 4.3 独立会话入口现状

- `scripts/afloat-session`：只支持 `--quick | --launcher | --desktop`，三种都 `exec qs -c afloat`（启动的是 Quick 宿主，仅通过 `AFLOAT_NATIVE_MODE` / `AFLOAT_NATIVE_EXECUTABLE` 影响其 NativeBridge）；没有不启动 `qs` 的 native 独立登录模式。
- 托管桥（`--managed-shell` stdin）已承载 `quit/ping/rail:0|1/inset:N/look:/ranks:/cover:/armed:/completed:/refused:/prefs:/preferences/commands:/resume-confirmation/hide/bar-layout:/bar-fullscreen:/bar-devices:/bar-hint:/bar-notices:/bar-calendar:/bar-media:/bt:/bell:` 等应用内状态；它们是宿主-子进程私有行协议，不等于独立 IPC，也不提供外部可调用的完整 41 方法面。
- `services/NativeBridge.qml` 的 `IpcHandler ipc` 暴露 `start()/stop()/preferences()` 等 Quick 侧控制面，以及 `AFLOAT_NATIVE_MODE` 读取 `Afloat/Native/mode`；这些仍由 Quick 持有，本次未改、未停用。

## 5. 待前沿模型定义的切换契约与验收缺口

### 5.1 不变量（本次已遵守，未来实现必须保持）

- 键桶只按 `-c afloat` 注册入口解析，绝不按工作树生成新桶。
- 合并写回保留未知 key、key 顺序、数组顺序、重复 `instanceKey`、大整数；临时文件 `fsync + rename` 原子替换；写前带版本备份；失败不改目标。
- 同一文件同一时刻单写入者；禁止 Quick 与 Native 双向 `watchChanges` 互写回环；切换必须先停用一方监听或通过显式 ownership lease，再启用另一方。
- 外部主题/Niri 输出先到私有临时目录与 Quick 产物逐行 diff；保留用户非受管注释与自定义段；不直接覆盖 `~/.config/niri/`、不回写旧 Muse 配置。
- 旧版本无法读取的新字段必须有兼容导出或禁止降级写入。

### 5.2 AC-14/15/16 未满足项

- [ ] **AC-14 写入权切换**：尚未定义单写入者 lease/交接状态机、Quick 监听暂停与恢复、首次导入备份校验、重启回读校验、失败回滚；native 尚无写入实现。颜色提取、主题同步、Niri 配色/热键生成、壁纸缓存、多屏换壁纸、启动分段等仍为 Quick 独有或未在 native 奠基。
- [ ] **AC-15 入口统一与一致性**：`scripts/afloat-session` 仍只启 `qs -c afloat`；native 无独立登录入口与完整 IPC；Niri 重连、长闲置、唤醒、跨屏缩放、全屏、显示器拔插、依赖晚到/进程异常退出的进程树/图层/焦点/总线/写入权一致性未验证。
- [ ] **AC-16 回退演练**：「回上一 Native 版 / 整套回 Quick」尚未设计；发布目录避半更新、配置不兼容先恢复可读版本、旧版包与用户新增数据保留方案均待定。
- [ ] **IPC 补全策略**：是扩展 v1 参数编码/新增方法，还是保持 v1 无参并另设控制协议；`afloat-ipc` 默认后端切换门控；带参方法（setBrightness delta、setLidScreenOff、setSinkVolume、debug 方法）和返回值（bool/string）如何回执；`lock.unlock` 的认证语义；`native start/stop` 与 Quick 监护的物理互斥由谁保证。

## 6. 只读证据索引

- 源码：`native/config_snapshot.{h,cpp}`、`native/bar_state.{h,cpp}`、`native/ipc_protocol.h`、`native/ipc_client.cpp`、`native/main.cpp`、`scripts/afloat-ipc`、`scripts/afloat-session`、`services/SettingsService.qml`、`services/BarLayoutService.qml`、`services/LauncherService.qml`、`services/NativeBridge.qml`、`.specs/native-migration-inventory.md`
- 私有演练：`/tmp/m2lab/roundtrip_drill.py`、`/tmp/m2lab/coverage.py`
- 演练产物：`/tmp/m2lab/prep/drill-report.json`（24/24）、`/tmp/m2lab/prep/before-hashes.txt`、`/tmp/m2lab/prep/inspect.json`、`/tmp/m2lab/prep/stage.txt`、`/tmp/m2lab/prep/staged/copy/{settings,layout,launcher}.json`
