# 区域 2 · settings.json / layout.json 写入交接与文件监听暂停/恢复状态机（AC-14 写入交接扩展）

> **状态**：已实现并验收，证据见 [`docs/native-launcher/shell/config-handoff.md`](../docs/native-launcher/shell/config-handoff.md)（托管真实 Quick 宿主 17/17、超时演练 5/5、旧版 `1a72bba6` 兼容 6/6，gate 均退出码 0、`reject` 0）。在 [native-config-lease.md](native-config-lease.md) 的 `launcher.json` 单域租约与 [native-config-store.md](native-config-store.md) 合并写入器基础上，把单写者租约扩展到 `settings.json` 与 `layout.json`，并补齐 Quick 侧「暂停文件监听/写盘 → 交出写入权 → 显式回读 → 恢复监听」的状态机。**不改日用启动入口、`scripts/afloat-ipc` 默认后端、`scripts/afloat-session`、`lock-test.qml`、真实配置桶或宿主机硬件；不新增或运行自动化测试套件。**

## 1. 问题与不变量

- 当前 Quick 是 `settings.json`（`SettingsService.qml`，500 ms 防抖 `writeAdapter()`）与 `layout.json`（`BarLayoutService.qml`，`saveLayoutModel()` 立即 `writeAdapter()`）的唯一写者，两者均 `watchChanges: true`、`onFileChanged: reload()`。Native 没有这两个文件的写入路径，只在设置中心发 `adjust:` / `edit:` 意图、顶栏右键菜单发 `bar-context:` 意图。
- 直接把写入交给 Native 会出现三类风险：双向文件监听回环（Quick 改内存 → 写盘 → 监听触发 reload → 再写）、Quick 旧内存覆盖 Native 已写入结果、Quick `onLoaded` 的归一化/迁移写回抹掉未知字段。
- 本包状态机必须保证：
  1. **同一文件同一时刻只有一个写入者**：Quick 只有在停止监听、停止写盘并 flush 在途写后才回复 `granted`；Native 只有在收到 `granted` 后才调用 `ConfigStore` 写盘；写盘后立即 `release`，Quick 恢复监听并从文件显式 `reload()`。
  2. **保真**：Native 对 `settings.json` 仅按字段路径合并写（未知 key、key 顺序、数组顺序、重复项、大整数保留）；对 `layout.json` 仅修改目标与受影响条目的 `section` / `order` 字段（未知字段、条目数组顺序、未知/重复条目保留），经版本备份 + 原子替换。
  3. **无回环**：租约期间 Quick 的 `watchChanges = false`、保存入口被拦截；恢复监听后的显式 `reload()` 引起的 adapter 更新/归一化写回被抑制，不把 Quick 内存态写回覆盖 Native 结果。
  4. **可回退**：旧宿主（不认识 `config-lease:2`）→ Native 收不到 `ready`，所有动作继续走旧 `adjust:` / `edit:` / `bar-context:` 意图；旧 Native（不发 `config-lease:2`）→ Quick 不启动 v2 状态机，行为不变；`config-lease:1`（launcher rail）完全保持。
  5. **失败不双写**：请求超时（800 ms）时 Native 发 `cancel` 并放弃本次写入（不 fallback，不输出旧意图），忽略迟到 `granted` 并立即 `release`；仅当 Quick 明确 `denied`（服务未就绪）时 Native 走旧意图路径（此时 Quick 未持有租约）。

## 2. 桥协议（`config-lease:2`）

能力行与旧 `config-lease:1` 并存；`native/bridge.h` 的 `config-lease:` 64 KiB 白名单已覆盖全部新行。

| 方向 | 行 | 语义 |
| --- | --- | --- |
| Native → Quick | `config-lease:2` | mounted 后能力声明（紧跟 `config-lease:1` 输出）；旧宿主忽略 |
| Quick → Native | `config-lease:2:ready` | 宿主支持 v2；每代一次，条件 `mounted && active` |
| Native → Quick | `config-lease:2:acquire:<domain>` | 申请写租约；`domain ∈ {settings, layout}`；Native 仅在收到 `ready` 后发送 |
| Quick → Native | `config-lease:2:granted:<domain>` | 已停监听、停写、flush 完成，Native 可写 |
| Quick → Native | `config-lease:2:denied:<domain>` | 服务未就绪/不可用，未授予；Native fallback 旧意图 |
| Native → Quick | `config-lease:2:release:<domain>` | 写盘结束（无论成败）归还写入权，Quick 恢复监听并 reload |
| Native → Quick | `config-lease:2:cancel:<domain>` | 请求超时撤回；Quick 取消待授予或立即释放已授予 |

**Quick 侧每域状态**：

| 状态 | 行为 | 转移 |
| --- | --- | --- |
| `write`（默认） | Quick 是写者，文件监听开启 | `acquire`：若服务未就绪/未加载 → 回 `denied` 留在 `write`；若就绪 → 执行暂停（停 debounce 并立即 flush 在途写、`watchChanges=false`、`externalWriter=true`）→ `granted` 并回 `granted`；若正在 reload/suppress 写入窗口内 → 启动 50 ms 重试定时器（最多约 750 ms），成功则授予，超时或收到 `cancel` → 清待授予（`granted` 状态下收到 `acquire` 幂等回 `granted`） |
| `granted` | Quick 不监听、不写盘；`save()`/`onAdapterUpdated` 被忽略 | `release` 或 `cancel`：`externalWriter=false`、抑制自身保存、`watchChanges=true`、`reload()` → `write` |
| 断线/停止/新代 | `reconcile()` 启动新代、`!wanted`、`onExited` | 对所有活动域执行释放（恢复监听与 reload），复位状态与能力标记 |

**Native 侧每域状态**：

| 状态 | 行为 | 转移 |
| --- | --- | --- |
| `idle` | 无请求 | 动作触发且 `ready` → 入队并发送 `acquire`、启动 800 ms 计时 → `requesting` |
| `requesting` | 等待回执；后续同域动作入队（上限 8，满则直接走旧意图） | `granted` → 取消计时，执行写操作（`ConfigStore`），trace，发送 `release` → 取队列下一项或 `idle`；`denied` → 取消计时，执行 fallback 旧意图 → 取队列；超时 → 发送 `cancel`、丢弃本次、不 fallback → 取队列或 `idle` |
| `idle` 收到迟到 `granted` | 忽略并立即发送 `release` | 保持 `idle` |

`cancel` 期间队列：超时放弃当前请求，队列中的后续请求继续按顺序申请。

## 3. Native 写回域与动作

### 3.1 settings（原生设置中心首批直写行）

- `services/NativePreferences.js` 在 `prefs:2`（及 `prefs:1` 兼容投影）为下表白名单行附加只读元数据：`path`（`ConfigStore` 点分路径，键可含 `:`）与 `json`（与 `values` 等长的字符串数组，每项为对应值的 JSON 文本）。其余行、全部 `text` 行不带 `path`，继续走 `adjust:` / `edit:`。
- 旧 Native 二进制忽略额外 JSON key，仍按旧意图工作。
- 白名单（首批）：
  - `bar.height`、`bar.position`、`bar.floating`、`bar.floatingMargin`
  - `appearance.panelOpacity`、`appearance.screenRoundedCorners`、`appearance.screenCornerRadius`、`appearance.flashGlowEnabled`
  - `notifications.dnd`、`notifications.maxVisible`、`notifications.position`（`timeoutLow/timeout/timeoutCritical` 投影值量纲与 int 属性不一致，保留旧意图路径）
  - `controls.volumeStep`、`controls.brightnessStep`
  - `power.lidScreenOff`、`power.chargeLimitPercent`
  - `widgetSettings.clock.showDate`、`widgetSettings.clock.showDateWhenSimplified`、`widgetSettings.activeWindow.showIcon`、`widgetSettings.activeWindow.maxWidth`
  - `widgetInstanceSettings.brightness:0.levelReadout`、`widgetInstanceSettings.volume:0.deviceReadout`、`widgetInstanceSettings.network:0.showTraffic`、`widgetInstanceSettings.battery:0.showStateLabel`、`widgetInstanceSettings.media:0.minWidth`
- Native `apps.cpp::setPreferences` 解析可选 `path`（字符串 ≤160，字符集 `[A-Za-z0-9_.:-]`，不得以 `.` 开头/结尾或含 `..`）与 `json`（字符串数组，与 `labels` 等长，每项 ≤96 字节）；任一不合法则整份快照拒绝。
- Native `preferences.cpp::commit`：当 `managed && configLease && configLease->ready() && row.path 非空 && 目标 index 有效`（`value == -1` 用 `row.reset`）。
  - 向 `ConfigLease` 申请 `settings` 租约；`apply = ConfigStore::set("settings", path, jsonText)`；成功 trace `config_write domain=settings ok=1 created=… backup=… row=…`，失败 trace `config_write_failed domain=settings error=… row=…`。
  - `fallback` 输出原 `adjust:<snapshotRevision>:<row>:<value>`（捕获申请时的 revision 与值，不引用可能已销毁的页面对象）。
  - 发租约请求时不乐观改值；Quick 恢复监听后 `reload()` 更新 `SettingsService`，`prefs` 快照随 revision 递增重发，设置页显示新值；顶栏/服务随 SettingsService 变化即时更新并重发 `bar-layout:`。
- Quick `SettingsService.qml`：
  - 新增 `externalWriter`、`_suppressSave`、`_pendingWrite` 状态与 `pauseFileWriter()` / `resumeFileWriter()`。
  - `save()`：`externalWriter || _suppressSave` 时直接返回；否则 `_dirty=true; debounce.restart()`。
  - `debounce.onTriggered`：`_dirty=false; settingsFile.writeAdapter()`。
  - `pauseFileWriter()`：已 `externalWriter` 返回 true；`!settingsReady || !settingsFile.loaded` 返回 false；`_suppressSave`（正在 reload）返回 false（由 NativeBridge 重试）；否则停 debounce，若 `_dirty || debounce.running` 立即 `writeAdapter()` flush 并清 `_dirty`，`settingsFile.watchChanges=false`，`externalWriter=true`。
  - `resumeFileWriter()`：`externalWriter=false`，`_suppressSave=true`，启动 300 ms 抑制计时；`settingsFile.watchChanges=true`，`settingsFile.reload()`；`onAdapterUpdated` 仅在 `!_suppressSave && !externalWriter` 时 `save()`；`onLoaded` 的迁移 `save()` 亦被抑制；计时到期清除 `_suppressSave`。
  - `onFileChanged: if (!root.externalWriter) reload()`；`onLoadFailed` 的初次写入同样受 `!externalWriter && !_suppressSave` 守卫。
  - 租约窗口内 Quick 自身对 settings 的本地 `save()` 被忽略（以文件为准），边界见第 5 节。

### 3.2 layout（顶栏右键「向左移动 / 向右移动 / 移至下一分区」）

- 交接动作：`move-left`、`move-right`、`move-section`（由 `native/controls.cpp` 顶栏右键上下文菜单触发）。`layout-mode`、`shell-settings`、`remove` 仍发旧 `bar-context:` 意图给 Quick（此时 Native 未持有 layout 租约，Quick 正常写盘）。
- 新增 `native/layout_edit.{h,cpp}`：
  - 识别 `layout.json` 中 `layoutModel` 对象且含 `widgets` 数组的 v1 布局（`version` 缺失或 1）；legacy `left/center/right` 或异常格式 → 不支持直写（走旧 `bar-context:`）。
  - 读取视图按 Quick `BarLayoutModel.normalizeLayoutModel` 同口径：条目 `enabled !== false`、legacy id/source 归一为 `clock`、缺 `section` 归 `center`、缺 `instanceKey` 用 `id:<数组下标>`、缺 `order` 用数组下标，按 `(order, instanceKey)` 稳定排序；分区取 `left/center/right` 的可见条目。
  - `precheck`（读 `ConfigSnapshot` 副本）判断目标可定位且动作会产生变化；预检失败或越界/无变化 → 发送旧 `bar-context:`。
  - `apply`：只为受影响分区的**可见条目**重写 `section` / `order`（源/目标分区连续编号 0..n-1）；`move-section` 目标条目移入下一分区末尾；`remove` 不在此实现；未知字段、disabled 条目、条目数组顺序、重复条目保持原样。越界/定位失败抛出 `ConfigStore::MutationRejected`（`mutation rejected` 短原因），不写盘。
- Native `controls.cpp`：`Action::ContextAction` 对 `move-*` 且 `host.config.managed && host.configLease && host.configLease->ready()` 且预检通过时，向 `ConfigLease` 申请 `layout` 租约；`apply = ConfigStore::update("layout", applyLayoutMove)`，trace `config_write domain=layout ok=1 created=… backup=… action=…`；`fallback` 输出原 `bar-context:` 行；预检不通过直接发旧 `bar-context:`。
- Quick `BarLayoutService.qml`：
  - 新增 `externalWriter`、`_suppressWrite`、`pauseFileWriter()` / `resumeFileWriter()`、300 ms 抑制计时。
  - `saveLayoutModel` / `resetLayoutModel` 在 `externalWriter` 时拒绝写入并 `console.warn("[native] layout write skipped during lease")`（只改内存不落盘不可靠，直接返回）。
  - `pauseFileWriter()`：已 external 返回 true；`!layoutReady` 或 `_suppressWrite` 返回 false；否则 `layoutFile.watchChanges=false`、`externalWriter=true`。
  - `resumeFileWriter()`：`externalWriter=false`、`_suppressWrite=true`、计时 300 ms、`layoutFile.watchChanges=true`、`layoutFile.reload()`。
  - `onFileChanged: if (!root.externalWriter) reload()`。
  - **保真修正**：`layoutFile.onLoaded` 只在文件缺失初始化或 legacy（无 `widgets` 键）迁移时 `writeAdapter()`；已是 `widgets` 格式时只更新内存归一化视图，不自动回写磁盘（避免 Quick `reload()` / 重启时重排数组、丢掉未知字段）。`onLoadFailed` 的 `FileNotFound` 默认布局写入受 `!externalWriter && !_suppressWrite` 守卫。
- 写盘后 Quick `reload()` → `BarLayoutService.layoutModel` 更新 → `NativeBridge.barLayout` 重算并发送 `bar-layout:` → Native 顶栏重排；`BarLayoutService.seedInstanceSettingDefaults()` 在 reload 后仍运行（可能触发 SettingsService 默认值 save；若当时 settings 不在租约中，属于 Quick 正常写；不动 settings 租约状态）。

### 3.3 桥与 Native 装配

- `native/apps.h`：`Preference` 增加 `std::string path; std::vector<std::string> json;`。
- 新增 `native/config_lease.{h,cpp}`：`ConfigLease` 域枚举 `Settings/Layout`、每域 `idle/requesting` 状态、请求队列（≤8）、`enableV2()`、`ready()`、`request(domain, apply, fallback)`、`handleGranted/Denied/Cancel`、800 ms 计时（`TimerManager` 单次定时器）、stdout 行输出（`config-lease:2:acquire|release|cancel:<domain>`）与 trace。
- `native/controls.h`、`native/panel.h`：公共成员 `lazer::ConfigLease *configLease = nullptr;`（前置声明）。
- `native/main.cpp`：创建 `ConfigLease` 并注入 `barHost->controls.configLease`；新建 `Panel` 时注入 `panel->configLease`；mounted 输出块追加 `puts("config-lease:2");`；stdin 分发新增 `config-lease:2:ready` / `granted|denied:<domain>`（`cancel` 仅 Native→Quick，不需处理）；分发到 `configLease` 后返回 true 以适应 receipt 机制。
- `native/meson.build`：加入 `src/config_lease.cpp`、`src/layout_edit.cpp`。
- `native/config_store.h/.cpp`：新增 `struct MutationRejected { std::string reason; };`，`update()` 捕获后返回 `ok=false, code=2, error=reason`，其它异常仍为 `mutation failed`。
- `services/NativeBridge.qml`：新增 `configLeaseV2`、`settingsLeaseActive`、`layoutLeaseActive`、各域待授予计时与处理函数；`releaseConfigLease()` 扩展为释放 launcher + v1 与 v2 两域并记录日志；`reconcile()` 重置新属性；`SplitParser` 处理 `config-lease:2`、`config-lease:2:acquire:<domain>`、`config-lease:2:release:<domain>`、`config-lease:2:cancel:<domain>`。

## 4. trace 与日志

- Native trace：`config_lease_v2 ready=1`；`config_lease request domain=<d>`；`config_lease granted domain=<d>`；`config_lease denied domain=<d>`；`config_lease released domain=<d>`；`config_lease timeout domain=<d>`；`config_write domain=<d> ok=1 created=%d backup=%d row=%d|action=%s`；`config_write_failed domain=<d> error=<reason>`；`config_lease_skip action=<a> reason=<r>`；`config_lease stale_grant domain=<d>`。不打印配置值、原始路径或用户标识。
- Quick console：`[native] config lease v2 ready <gen>`；`[native] config lease granted <domain> <gen>`；`[native] config lease released <domain> <gen>`；`[native] config lease denied <domain> <gen>`；`[native] layout write skipped during lease`。
- 不新增桥能力白名单以外的长行；所有新行均为纯 ASCII、短行。

## 5. 边界与已知限制

- 租约按动作短时持有（一次设置修改或一次布局移动）：从 `acquire` 到 `release` 期间 Quick 对同域的自身写入/监听暂停；若此窗口内 Quick 侧服务（主题自动切换、壁纸变化等）触发 settings 修改，该修改不落盘，恢复时以文件为准（记录边界，不作为数据保证）。
- 设置中心 `text` 行（字体、壁纸路径、时间格式、桌面标签、托盘固定、城市/坐标等）及联动主题/外观字段（`colorScheme`、`themeAdaptation`、语言、模糊、字体比例等）仍走 `adjust:` / `edit:` 旧意图；`bar.cornerRadius` 不直写（原生顶栏圆角读 `appearance.screenCornerRadius`）。
- `remove`、`layout-mode`、`shell-settings` 仍走 Quick `bar-context:`；布局增删/拖放编辑器、Quick 设置中心布局编辑仍由 Quick 写 `layout.json`。
- `layout.json` 的 legacy 迁移路径仍由 Quick 一次性写回；已是 `widgets` 格式的文件 Quick 加载不再自动规范化写回（本包保真修正）。
- 不实现外部主题/Niri include 写入、不改 `scripts/afloat-ipc` 默认后端、不改 `scripts/afloat-session`、不改日用入口。

## 6. 验收与门禁

1. **A1 协议与设置直写（托管真实 Quick 宿主，隔离私有桶）**：mounted 后日志出现 `[native] config lease v2 ready` 与 `event=config_lease_v2 ready=1`；打开原生设置中心（`qs ipc -c afloat call native preferences`），切换「顶部栏 → 高度」或通知「免打扰」等白名单行：Native 日志 `config_lease request domain=settings` → `config_lease granted domain=settings` → `config_write domain=settings ok=1 backup=1` → `config_lease released domain=settings`；Quick 日志出现对应 granted/released；`settings.json` 目标字段更新且未知 key / key 顺序 / 大整数保留，生成 `backups/settings.json.vNNNN.bak` 与写前字节一致；设置页重绘显示新值；顶栏高度/样式实际变化（实拍前后截图并亲自看图）；`reject` 计数 0。
2. **A2 Quick 恢复监听与回环**：租约释放后经 `--config-set` 外部合并写 `settings.json`（`bar.height=52`），Quick 文件监听读回并更新顶栏，且未被 Quick 旧内存覆盖（A-05/A-06）；生命周期内未知字段仍在，服务无回环重写。
3. **B1 布局直写（托管）**：顶栏右键时钟 →「向左移动」：Native 日志 `config_lease request/granted domain=layout` → `config_write domain=layout ok=1 backup=1 action=move-left` → `released`；`layout.json` `clock:0 order=4`、`settings:0 order=5`，未知 field / 条目数组顺序 / 禁用项保持；顶栏齿轮移到时钟右侧（07 实拍）。再执行「移至下一分区」：`action=move-section`，`clock:0 section=left order=3`，右区重编号 0..4，左区媒体后出现时钟（07c 实拍）；`bar-layout:` 重发且无 reject；`check-shell.sh --all` 退出码 0。
4. **B2 布局回退**：`remove` 仍经 Quick 旧路径正常移除 `settings:0` 并写盘，且无 layout 租约日志（B-05、08/09 实拍）；legacy 布局在 Quick 启动时即被归一化写回，运行期预检不通过会退回旧 `bar-context:` 分支，未单独实拍。
5. **C1 旧宿主/旧 Native 兼容**：旧版 `1a72bba6` 二进制 + 当前 Quick：无 `[native] config lease v2 ready`/v2 日志，`prefs:1` 无新 `path/json` 字段，设置修改仍走 `adjust:` 写入并回显 49，旧二进制启动不改写含未知字段的 `layout.json` 种子，`check-shell.sh --all` 退出码 0、`reject` 0（L-00..L-03、F 实拍）。旧二进制早于顶栏右键菜单，旧 `bar-context:` 路径由 B-05 覆盖；新 Native 未收到 `ready` 时不发 `acquire`（`ConfigLease::request` 在 `v2=false` 返回 false，保持旧意图）。
6. **C2 超时/拒绝**：超时演练（SIGSTOP Quick 后按 `Right`）验证 800 ms 后 `config_lease timeout domain=settings` + `cancel`、无 `config_write`、`settings.json` 字节不变；SIGCONT 后迟到授予记录 `stale_grant` 并 `release`，值仍 48；再次调整恢复正常写入 49（T-01..T-03、01 实拍）。`denied` 由 Quick 就绪判断/重试定时器守卫，未在真实宿主中强制触发。
7. **门禁**：`meson compile -C ../neon-build/build -j 2`；`scripts/check-shell.sh --all`（托管真实 Quick 会话存活时）退出码 0、零 reject；`bash scripts/check-theme-tokens.sh`；`python3 scripts/native-inventory.py | cmp - .specs/native-migration-inventory.md`；`git diff --check`；旧版 `1a72bba6` 兼容回归。证据落盘 `docs/native-launcher/shell/config-handoff.{md,txt,png}`，并亲自查看实拍拼图。

## 7. 实现清单（文件）

- `services/NativePreferences.js`：白名单行的 `path` + `json` 元数据。
- `services/SettingsService.qml`、`services/BarLayoutService.qml`：写入暂停/恢复、监听暂停/恢复、抑制 reload 写回、`layoutFile.onLoaded` 保真修正。
- `services/NativeBridge.qml`：v2 能力握手、按域授予/延迟授予/拒绝、释放/取消、断线清理。
- `native/config_lease.{h,cpp}`、`native/layout_edit.{h,cpp}`（新）。
- `native/apps.h/.cpp`、`native/preferences.cpp`、`native/controls.h/.cpp`、`native/panel.h/.cpp`、`native/main.cpp`、`native/meson.build`、`native/config_store.h/.cpp`。
