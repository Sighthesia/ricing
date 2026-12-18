# M7 · 原生桌面候选：独立会话入口、配置直写、全屏与发布回退（AC-15 / AC-16）

> **状态**：已实现并完成隔离候选验收（证据见 [candidate-session.md](../docs/native-launcher/shell/candidate-session.md)）；总计划 AC-15/AC-16 保持未勾选，待真实锁屏与实机验证。在[独立模式 IPC](native-ipc-standalone.md)、[配置写入器](native-config-store.md)、[写入交接](native-config-handoff.md)与 M3–M5 分域实现的基础上，把 `afloat-native --shell` 作为**私有会话内的完整桌面候选**：不启动 `qs` / QML，所有日常入口指向同一原生进程，独立配置直写并热载，补齐独立全屏判定与发布/回退演练。**不改日用启动入口（`scripts/afloat-session`、`qs -c afloat`、`binds.kdl`、`misc.kdl`、`Afloat/Native/mode`）、`lock-test.qml`、真实 `~/.config/afloat/*` 或宿主机硬件；不启动第二个实屏 `qs`；不新增或运行自动化测试套件。** 候选入口仅在隔离 Niri/Xvfb 私有会话中运行。

## 1. 目标与不变量

- **单客户端**：候选会话只有 `afloat-native --shell` 及其必要子进程；没有 `qs`/Qt Quick/QML 进程。Niri 图层（顶栏、壁纸、启动器/弹层）全部来自该进程；通知总线名、MPRIS/声音/设备/托盘状态与配置写入权都归它。
- **入口统一且保参**：候选入口 `scripts/afloat-native-session` 读取发布根 `mode/current`，在私有 Niri 配置中生成与 Quick 同语义的 `afloat-hotkeys.kdl`（launcher/island/settings 热键、overview backdrop layer-rule、`environment` 块），并把 `AFLOAT_IPC_BACKEND=native` + 绝对 `AFLOAT_NATIVE` 注入所有 spawn；`scripts/afloat-ipc` 的参数解析与回执语义保持原样。`settings toggle` / `native preferences` 在独立模式下打开/切换原生设置页。
- **配置单一写者且可热载**：独立模式没有 Quick 监听/防抖写者。`ConfigStore` 是 `settings.json` / `layout.json` / `launcher.json` 的唯一写入器（版本备份 + 原子替换 + 未知字段保真）；写入后 Native 从磁盘重新投影 `BarSettings`、布局、壁纸/主题取色、通知配置与设置页模型，立即反映到运行中的顶栏/面板/设置页，不要求重启。
- **独立全屏自动隐藏**：不依赖 Quick 的 `bar-fullscreen:` 推流，Native 从 Niri 的 `WindowsChanged` / `WindowLayoutsChanged` / 工作区事件取活动工作区与窗口布局 `tile_size`，按与 `services/FullscreenDetect.js` 相同的「聚焦/唯一窗口铺满输出减容差」规则逐输出判定；`autoHideFullscreen` 设置热改生效，`debugFullscreenBar state` 返回真实逐输出状态。
- **健壮性（AC-15）**：Niri 事件流断开后清空窗口并按 2 s 重试、不重放动作，重连恢复；长闲置后 IPC/时钟/焦点恢复；依赖晚到（PipeWire、MPRIS、托盘）后自动重连并可用；进程异常退出后图层、总线名、进程树与 IPC 端点无残留并可重启恢复；1.25× 分数缩放与全屏下顶栏/启动器/设置页布局正确；多输出热拔插沿用已有 `multi-output` 路径并在私有双输出会话复核。
- **发布与回退（AC-16）**：
  - `native/deploy.py` 管理不可变发布目录：`releases/<id>/` 校验 `SHA256SUMS` 后经临时目录+原子改名落盘；`current`/`previous` 为原子替换的符号链接，`mode` 文件原子写 `native|quick`。
  - 切换/回退前用目标二进制的 `--inspect-config`（只读）探测当前配置可读性；不兼容时**不切换并保留/恢复可读版本**，不修改或删除配置。`rollback-native` 回上一 Native 版；`rollback-quick` 整套回 Quick（仅改 `mode`，保留所有发行目录与配置/备份/用户新增数据）。
  - 半更新不可见：读取方只看到完整校验过的 release 目录；失败/被篡改的安装不改变 `current`。

## 2. 实现清单

### 2.1 `scripts/afloat-native-session`（候选会话入口）

- 仅允许隔离会话（`AFLOAT_ISOLATED_NIRI=1` 且 `XDG_RUNTIME_DIR=/tmp/afloat-niri.*/runtime`），否则退出 2 并提示先用 `isolated-session.sh isolated-niri-run.sh --command`。
- 必须显式提供 `AFLOAT_DEPLOY_ROOT`；读取 `<root>/mode`（缺省 `quick`）与 `<root>/current`。`mode=quick` 时 `exec scripts/afloat-session --quick`（整套回 Quick，未改脚本默认分支）；`mode=native` 时解析 `current` 指向的 `afloat-native`，缺失/不可执行则回退 Quick 并记录。
- 单宿主互斥：`$XDG_RUNTIME_DIR/afloat-native-session.lock` 上 `flock -n` 独占，已有会话时退出 1。
- 生成 `$HOME/.config/niri/afloat-hotkeys.kdl`（原子替换）并在 `$HOME/.config/niri/config.kdl` 缺失 include 时补 `include "./afloat-hotkeys.kdl"`（与 Quick `NiriService.syncManagedHotkeys()` 相同约定）：
  - 顶部 `environment { AFLOAT_IPC_BACKEND "native"; AFLOAT_NATIVE "<release>/afloat-native"; }`；
  - `binds`：`Super+Shift+Space` → `island toggle`、`Super+Shift+V` → `island openClipboard`、`Super+Shift+Slash` → `island openShortcuts`、`Super+Shift+D` → `settings toggle`；
  - 每条 spawn 为 `spawn "env" "AFLOAT_IPC_BACKEND=native" "AFLOAT_NATIVE=<…>" "sh" <helper> <target> <action>`，保证即使 spawn 环境缺少注入也指向同一原生客户端且保留 `scripts/afloat-ipc` 入口；
  - 保留 overview-backdrop 的 `layer-rule`。
- 监督启动：`afloat-native --shell` 单进程；记录 `event=candidate_start mode=native release=<id> pid=<pid>`、`event=candidate_exit code=<n> signal=<n>`；`SIGTERM/SIGINT/SIGHUP` 转发子进程并等待；子进程异常退出时清理锁并返回其退出状态（不循环重启），供异常退出演练与重启恢复。

### 2.2 `native/deploy.py`（不可变发布、指针与回退）

- 子命令（`--root DIR` 必填，拒绝操作非目录/符号链接根以外的路径）：
  - `status [--json]`：输出 `mode`、`current`、`previous`、releases（id/VERSION/二进制 SHA-256）。
  - `install <bundle-dir>`：校验 bundle 必需文件与 `SHA256SUMS`（拒绝缺失、路径穿越、校验不符、符号链接）；计算 `id=<afloat短rev>-<binary前8位>`；复制到 `releases/.tmp-*` 后原子改名（已存在同 id 不同摘要则拒绝，同摘要幂等）；对当前配置探测 `--inspect-config`：成功则 `previous=旧current`、`current=新id`、`mode=native`；失败则保留旧指针/模式并退出 1，输出 `installed <id> but refused to activate: configuration unreadable (...); keeping current=..., mode=...`（不写配置；已校验的 release 目录保留在 `releases/`，读取方不可见）。
  - `rollback-native`：目标为 `previous`；重新校验目标 `SHA256SUMS` 与配置可读性（探测失败则拒绝并保留当前可读版本）；成功则交换 `previous=旧current`、`current=目标`，`mode=native`。
  - `rollback-quick`：仅原子写 `mode=quick`，保留全部 release 目录、指针、配置、配置备份。
  - `use <id>`：切换到已安装 release（同样校验 + 探测；成功设 `previous=旧current`、`current=id`、`mode=native`）。
  - `probe`：只用目标二进制读配置并返回可读性（供演练检查）。
- 原子操作：指针用 `symlink` 到临时名后 `os.replace`；`mode` 用同目录临时文件 `fsync` 后 `os.replace`；目录改名与父目录 `fsync`。从不删除 `releases/`、配置或备份。
- 配置目录沿用 Native 规则：`AFLOAT_STATE_DIR` 优先，否则 `$XDG_STATE_HOME/quickshell/by-shell/<md5($XDG_CONFIG_HOME/quickshell/afloat/shell.qml)>`。

### 2.3 独立模式的功能与配置接线

- **独立设置页投影** `native/standalone_prefs.{h,cpp}`：从 `ConfigSnapshot` 生成与 `prefs:2` 同形的快照（6 页：外观/顶部栏/通知/操控/电源/组件），仅包含带 `path`/`json` 直写元数据的 toggle/slider/choice 行（外观 7、顶部栏 6、通知 6、操控 2、电源 2、组件 8 行）；值/默认值/最近邻 slider 语义与 `services/NativePreferences.js` 对应字段一致；排序键与关键词支持 launcher 搜索直达；`AppIndex::setPreferences(snapshot, local=true)` 接受独立快照并保持行数/顺序稳定。样式角色由当前 `lazer::Look` 近似映射 `settings*` 角色。
- **独立直写与热载**：
  - `native/preferences.cpp::commit`：`!managed` 且行有 `path/json` 时直接 `ConfigStore::set("settings", path, json)`，trace `config_write domain=settings ok=1 ... via=standalone`，成功后调用 `Panel::onConfigChanged` 回调，由 `main.cpp` 从磁盘重载。
  - `native/controls.cpp` 顶栏右键：独立模式也启用上下文菜单（`bar.cpp` 去掉 managed 守卫）；`move-left/move-right/move-section` 用 `layout_edit` + `ConfigStore::update("layout")` 直接写，trace `config_write domain=layout ok=1 ... via=standalone`，写后重载；独立模式菜单不提供 Quick 专用的 `layout-mode`/`remove`；`shell-settings` 打开原生设置页。
  - 独立设置图标：顶栏 `ideal("settings")` 在独立模式也返回宽度 36；点击/设置热键打开或关闭原生设置页。
  - `Panel` 增加 `onConfigChanged`；`main.cpp` 的 `reloadStandaloneConfig()`：重读 `ConfigSnapshot` → `BarSettings` 投影 → 更新 `barHost->settings`（比较高度/位置/边距/浮动/圆角/透明度/时钟/组件配置/通知/步长）→ 同步 `Controls`（`syncSources`/`syncSpectrum`/`notices->configure`/刷新）→ 按差异更新 `bars` 布局/重绘、`panel->setInsets`、全屏状态 → 更新壁纸配置与 `PaletteService::startStandalone`（壁纸/主题/适配/辉光变化时）→ `applyPalette` → 重建独立设置页模型并 `panel->preferencesChanged()`。
  - `Notices::configure(Config)`：主线程排入 worker 命令更新 `dnd/maxVisible/timeouts`（`claimBus` 不变），使通知设置热改即时生效。
- **IPC 路由**：`ipc_protocol.h` 追加 `settings.toggle` 与 `native.preferences`（v1 无参），`main.cpp::handleIpc` 在独立/托管均校验后：独立模式打开/关闭设置页并回执 `ok`；托管模式由既有 `managed-by-quick` 守卫拒绝。能力串追加两项，旧版客户端未知方法仍按原语义返回错误。
- **独立全屏**：`native/niri.{h,cpp}` 为 `Window` 增加 `tileWidth/tileHeight`（解析 `layout.tile_size`，`WindowLayoutsChanged` 更新并触发尺寸变化），增加 `niri_connected` / `niri_disconnected` trace（仅在真实连接/断开切换时）；`main.cpp` 在独立模式下按 `FullscreenDetect` 等价规则计算每输出 `fullscreen`（活动工作区 → 聚焦/activeWindow/唯一窗口 → `|tile - logical| <= 3/scale + 0.5`），更新 `outputFullscreen` 并逐条 `setFullscreenState(autoHide, fullscreen, hostPinned=false)`，变化时 trace `fullscreen_state output=… fullscreen=…`。托管模式保持 `bar-fullscreen:` 推流不变。

## 3. 验收与实拍

隔离 Niri/Xvfb（1280×800，私有 D-Bus/PipeWire/MPRIS/托盘夹具/设备假桩，`AFLOAT_STATE_DIR` 私有配置桶）；候选入口由 `scripts/afloat-native-session` 在 `isolated-session.sh` + `isolated-niri-run.sh --command` 内启动。全部实拍需亲自查看截图。

1. **C1 候选启动与进程/图层/焦点/总线一致性**：候选入口启动后进程树只有 `afloat-native --shell`（无 `qs`/Qt），Niri `layers` 列出顶栏/壁纸/启动器层且全部来自该进程；原生 IPC `status`=`desktop`、`capabilities` 含新增路由；生成的 `afloat-hotkeys.kdl` 通过 `niri validate`，解析其 spawn 命令在剥离 `AFLOAT_*` 的环境下执行能打开/关闭启动器（且 `island`/`settings` 路由正确）；`org.freedesktop.Notifications` 总线名属于该 PID，退出/被杀后释放；配置写入仅由 Native 产生备份（无其他写者）。
2. **C2 独立设置与布局直写热载**：`settings toggle` 打开原生设置页；把顶部栏高度 48→49、位置切到底部再恢复，`settings.json` 未知 key/大整数/数组顺序保留并产生 `vNNNN` 备份；顶栏高度/位置即时变化（截图）；修改颜色方案/壁纸模式/通知勿扰/组件配置等触发对应热载；顶栏右键 `move-left`/`move-section` 经 `ConfigStore` 写回 `layout.json` 且保留未知字段、顶栏顺序即时变化（截图）；再次用 `--inspect-config` 校验。
3. **C3 独立全屏**：打开真实窗口并 `niri msg action fullscreen-window`，顶栏收起（截图）、`debugFullscreenBar state` 报对应输出 `fullscreen=true`；边缘唤回与退出全屏恢复（截图）；关闭 `autoHideFullscreen` 热改后全屏保持显示。
4. **C4 缩放、Niri 重连、依赖晚到与唤醒**：1.25× 下顶栏/启动器/设置页布局（截图）；通过私有 Niri socket 代理强制断开连接，trace 出现 `niri_disconnected` → 约 2 s 后 `niri_connected`，窗口/工作区状态重新同步、IPC/启动器仍正常；先启动 Native 再启动私有 PipeWire/MPRIS/托盘夹具，音量 IPC、媒体状态与托盘出现（截图/回读）；闲置后 `power-off-monitors`/`power-on-monitors` 或 SIGSTOP/SIGCONT 后时钟与 IPC 恢复。
5. **C5 异常退出与重启**：SIGKILL Native 子进程后候选监督进程记录退出状态并退出；无残留进程/图层/总线名；再次启动候选（孤儿 IPC socket 锁自动回收）正常恢复顶栏与配置读取；SIGTERM 正常退出 trace `event=exit`。
6. **R1 发布与回退（AC-16）**：在私有部署根安装旧版 `launcher-1a72bba6` 与当前候选发行包；`status` 显示两版与当前/上一指针；`rollback-native` 后 `current` 指向旧版且旧版 `--inspect-config` 可读，用户新增配置 key 与新版写入 key 全部保留、配置字节未被删除/重写；再次 `use` 新版恢复；篡改 bundle/半拷贝被拒绝且 `current` 不变；构造不可读配置/不兼容布局时 `install`/`rollback-native` 拒绝并保留可读版本；`rollback-quick` 后 `mode=quick`，候选入口解析为 `scripts/afloat-session --quick`（隔离会话内验证回退入口启动 Quick），所有 release 目录、配置与备份保留。
7. **门禁**：纯原生候选无 QML 日志，等价门禁为候选日志零 `ERROR`/`failed` 且无 `reject`（若同轮运行托管/旧版 Quick `check-shell.sh --all` 亦须退出码 0）；`bash scripts/check-theme-tokens.sh`、`python3 scripts/native-inventory.py | cmp - .specs/native-migration-inventory.md`、`git diff --check` 退出码 0；旧版 `1a72bba6` 兼容回归按需在同包运行并保持 gate 0。

## 4. 证据与文档

- 证据落盘 [`docs/native-launcher/shell/candidate-session.md`](../docs/native-launcher/shell/candidate-session.md) / [`candidate-session.txt`](../docs/native-launcher/shell/candidate-session.txt) / [`candidate-session.png`](../docs/native-launcher/shell/candidate-session.png)，并更新 `docs/native-launcher/shell/README.md` 与 `docs/native-launcher/release.md` 回退说明；总计划 AC-15/AC-16 保持未勾选直到真实锁屏与实机验证完成，本包只记录 M7 候选隔离结果。
- 本包已验证（隔离实拍 + 日志）：C1 17/17、C2（height 48→49、dnd、move-left、保真与备份、`--inspect-config`）、C3 全屏收起/恢复与 `autoHideFullscreen` 关闭后保持显示（`fsauto3` 2/2）、C5 崩溃/重启 5/5、1.25× 2/2、Niri 断连重连 1/1、依赖晚到 4/4、120 s 闲置/DPMS/STOP-CONT 1/1、R1 发布/回滚/拒绝/Quick 回退 10/10、KWin 私有双输出 4/4；同包托管 Quick 回归 17/17（gate rc=0、reject 0）与旧版 `1a72bba6` 兼容 6/6（gate rc=0、reject 0）。
- 本包未覆盖（诚实记录，不据此勾 AC）：顶栏位置切换、颜色方案/壁纸模式热载、独立 `move-section`、全屏边缘唤回、1.25× 设置页布局、真实物理多屏、真实 GPU/实屏、真实 PAM 锁屏与登录入口；`R1-09` 隔离下 Quick 停留在启动锁黑屏阶段，仅验证回退入口与数据保留。
