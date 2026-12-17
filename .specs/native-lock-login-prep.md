# 区域 3 预研 · 独立锁屏与正式登录入口切换（M8 AC-17/18、M9 AC-19/20）

> **状态**：仅只读盘点与差距记录。**未运行 `lock-test.qml` / `AFLOAT_LOCK_SELFTEST=1`；未修改日用启动入口（`qs -c afloat`、`binds.kdl`、`misc.kdl`、`Afloat/Native/mode`）或任何 PAM/systemd/自启配置；未在当前会话启动第二个实屏 `qs`；未触碰宿主机真实亮度/Wi-Fi/蓝牙/通知历史/`~/.config/afloat/*`。** 锁屏与登录入口的唯一所有权仍在 Quick，交接状态机留给前沿模型定义。
>
> **勘误（2026-12-17）**：经 Agy Claude Opus 5.5 独立只读审查后补充：退出阶段在 PAM 成功后也会由 `_exitFailsafe` 兜底强制释放；`scripts/afloat-session` 的 `--launcher/--desktop` 分支仍强制 `AFLOAT_IPC_BACKEND=quick`、不导出 `AFLOAT_NATIVE`，可执行文件缺失时回退 Quick，并遵循 `XDG_CONFIG_HOME`。

## 1. Quick 锁屏与认证现状

### 1.1 `modules/lock/` 文件与职责

| 文件 | 行数 | 职责 |
| --- | ---: | --- |
| `Lock.qml` | 745 | `WlSessionLock` 唯一拥有者；启动/手动锁定状态机、失败兜底、桌面待机握手、启动锁标记、`IpcHandler target:"lock"`。 |
| `LockSurface.qml` | 1097 | 每输出 `WlSessionLockSurface`；锁屏视觉、密码输入、退出/启动波幕信号。 |
| `LockSurfaceLogic.js` | 524 | 输入/背景模式/启动波幕判定等纯逻辑。 |
| `LockBackdrop.qml` | 353 | 锁屏背景与壁纸展示。 |
| `LockActionBar.qml` / `LockActionButton.qml` | 225 / 187 | 锁屏底部动作与会话动作按钮。 |
| `OsuPasswordDot.qml` | 208 | 密码胶囊圆点（静态 32 格由 `LockSurface` 声明）。 |
| `LockSnapshot.qml` | 138 | grim 抓图聚合、超时回退。 |
| `LockContext.qml` | 108 | `PamContext` 密码会话封装，只暴露瞬态 UI 状态。 |
| `LockController.js` / `LockLogic.js` | 84 / 38 | 状态与失败转移。 |
| `StartupLockLogic.js` | 49 | 启动锁会话键/标记匹配、背景模式选择。 |
| `WallpaperClockLayout.qml` | 79 | 锁屏时钟位置（配合 `ClockPlacementService` / Python cv2 空白区检测）。 |
| `LockGrimCapture.qml` | 41 | 调 `grim -t jpeg -q 85 -o <output>`，按屏输出到 `$XDG_RUNTIME_DIR/afloat-lock/afloat-lock-<gen>-<idx>.jpg`。 |
| `qmldir` | 11 | 注册上述组件。 |

### 1.2 生命周期与启动锁

- **唯一锁拥有者**：`Lock.qml` 是 `WlSessionLock` 的唯一实例，每屏一个 `LockSurface`；状态 `idle → preparing → locked → exiting → idle`。`holdsDesktop = _state !== idle`，并据此驱动 `Services.DesktopStandby.begin(photographsDesktop)` / `end()`，确保 Quick 各桌面表面（bar、通知、面板、controls 等）完成退场后 `DesktopStandby` 清空，锁屏才继续抓图/接管。
- **请求入口**：`lock(startup: bool)` 仅在 `idle` 接受；手动锁沿用配置的 `backgroundMode`（常见为 `screenshot`），启动锁由 `StartupLockLogic.backgroundModeFor(configured, startup=true)` 强制 `wallpaper`（启动时桌面尚未成形，截图只会记录半成品；锁屏表面自行揭示壁纸）。日常 `IpcHandler target:"lock"` 暴露 `lock()`、`unlock()`、`isLocked()`；`SessionService.onLockRequested` 触发 `requestSessionLock()`。
- **初始/退出兜底**：`_prepareFailsafe` / `_exitFailsafe` 定时器覆盖准备与退出阶段；`lock-test.qml` 另设 `selfTestDelayMs: 5000`，仅用于人工探针。
- **`unlock()` 语义**：**绝不直接释放锁**。`LockContext` 通过 PAM 成功后才进入 `locked → exiting`；各屏 `_surfaceExitFinished` 集齐后才 `sessionLock.locked = false`。若退出动画或桌面等待卡住，`_exitFailsafe` 也会在认证成功进入 `exiting` 后才武装（`LockController.armExitFailsafe` 只允许 `locked → exiting`），超时后经 `_finishRelease()` 强制释放（`Lock.qml:619-634, 685-698`；`exitFailsafeShouldRelease` 要求 `armed && state === exiting`）；它仍以 PAM 成功为前提，不是免认证后门。`resetAuth` / `cancelPreparation` 只复位认证/准备态，不放行。`_selfTestRelease()` 仅在 `AFLOAT_LOCK_SELFTEST=1` 且 `_selfTestArmed` 时绕过 PAM（配合 `AFLOAT_LOCK_WALLPAPER`）；这是自测专用后门，**本次未触发**，生产语义不得移植为 `lock unlock` 的免认证路径。
- **启动锁一次性**：标记文件 `Quickshell.cacheDir + "/startup-lock-session"`。`StartupLockLogic.sessionKey(NIRI_SOCKET, XDG_SESSION_ID)` 优先用 `NIRI_SOCKET`，空则用 `XDG_SESSION_ID`；`markerMatches(markerText, key)` 相等表示**同一合成器会话已自动锁过**；`NIRI_SOCKET` 每次 niri 重启都会变化，因此新 niri 会话重新启用启动锁，而同一 niri 内的 Quickshell 重载保持匹配。启动锁请求跳过 grim 抓图，等待 `startupWallpaperReady` / `startupChromeReady`（`StartupRevealLogic.waveAllowed`）后才起波。
- **`LockSurface.qml` 约束**：静态声明全部层，不使用 `Repeater` 动态视觉子项；密码胶囊 32 格 `OsuPasswordDot` 静态声明；输入走 `SurfaceLogic.passwordInputEdit`；向 `Lock.qml` 回报 `onReleaseRequested`、`onExitWaveStarted`、`onStartupWaveStartedSignal`、`onStartupEntryFinishedSignal`；属性包含 `lockContext/snapshot/wallpaperPath/decodeRatio/captureExpected/startupRevealAllowed` 等。
- **PAM 配置**：`LockContext.qml` 使用 `PamContext { config: "passwd"; configDirectory: Quickshell.shellPath("assets/pam.d") }`；`assets/pam.d/passwd` 含 `pam_faillock preauth`、`pam_unix nullok success=1 default=bad`、`pam_faillock authfail default=die`、`authsucc`。PAM 会话结果成功才回 `unlocked()`；失败显示 `pam.message` 或错误枚举。
- **`shell.qml` 编排**：根级先挂 `WallpaperBackground`，再挂 `LockModule.Lock { id: lockModule }`（早于 chrome）；`Qt.callLater(() => lockModule.startupLock())`，`selfTestEnabled` 时不调用；桌面 chrome 的 `barArrivalAllowed: lockModule.startupLockSettled && !lockModule.holdsDesktop`；`wallpaperBackground.adoptStartupLock()` 响应 `onStartupLockEngaged`；并绑定 `startupLockExpected/startupLockSettled/startupEntrySettled` 等启动门与兜底逻辑。启动顺序为「壁纸/锁屏先于 bar 与 chrome」。

### 1.3 会话动作（`SessionService`）

- `SessionService.qml` / `SessionServiceLogic.js`：支持 `lock / logout / suspend / reboot / shutdown`；`logout` 用 `loginctl terminate-session <XDG_SESSION_ID>`（无 session id 不可用），`suspend` → `systemctl suspend`，`reboot` → `systemctl reboot`，`shutdown` → `systemctl poweroff`；`lock` 只发 `lockRequested()` 信号，不直接执行外部命令。单 `Process` 在途，有成功/失败文案。
- `DesktopStandby.qml`：单例 `begin(photographsDesktop)` / `end()`，`register/unregister/report(key)`、`isClear()`、`cleared()`；Quick 各表面注册并报告退场，供 `Lock` 抓图前等待。

### 1.4 当前登录入口与运行形态

- `scripts/afloat-session` 仅支持 `--quick | --launcher | --desktop`；三种都 `exec qs -c afloat`。脚本先校验 checkout 的 `shell.qml` 与 `${XDG_CONFIG_HOME:-$HOME/.config}/quickshell/afloat/shell.qml` 为同一文件（`-ef`），并在 `qs ipc -c afloat show` 存活时拒绝启动。默认导出 `AFLOAT_NATIVE_MODE=quick`、`AFLOAT_IPC_BACKEND=quick`，清掉 `AFLOAT_NATIVE_EXECUTABLE`；`--launcher/--desktop` 取 `AFLOAT_NATIVE` 或 `$root/Afloat/Native/afloat-native`，仅在可执行文件存在时设置 `AFLOAT_NATIVE_MODE` 与绝对 `AFLOAT_NATIVE_EXECUTABLE`，否则回退 Quick；**这两个模式仍强制 `AFLOAT_IPC_BACKEND=quick`、不导出 `AFLOAT_NATIVE`，仍由 Quick 作为宿主启动其 `NativeBridge`。**
- `docs/native-launcher/replacement/README.md` 记录当前仍是混合桌面：入口、版本切换与锁屏所有权未正式移交给 Native；`Afloat/` 是构建/安装输出（gitignore），其中 `Afloat/Beat/` 的 Qt 插件产物属于 Quick 链接路径，不能当作 Native 独立能力。
- 日用配置文件 `~/.config/niri/binds.kdl`、`misc.kdl`、`Afloat/Native/mode` 不在本仓库跟踪范围；本次只读确认，未修改。

## 2. Noctalia 参考实现与 Native 现状

### 2.1 未链接的 Noctalia 参考

Noctalia 的以下实现存在，但**不在 `native/meson.build` 编译的 `lib/` 集合内，当前 `afloat-native` 不链接**：

- 锁屏：`src/shell/lockscreen/lock_screen.{h,cpp}`（`ext_session_lock_v1`、每输出 `LockSurface`、`primeDesktopCaptures`、`PamAuthenticator`、`FingerprintAuthenticator`、grace period、sleep/resume/output power hooks、`SessionActionRunner`、greeter 同步）、`lockscreen_transition_node/program`。
- 认证：`src/auth/pam_authenticator.*`、`pam_helper_main.cpp`、`pam_helper_protocol.h`、`fingerprint_authenticator.*`（helper 进程/协议与权限隔离参考）。
- 会话/空闲：`src/idle/*`、`idle_manager`、`src/dbus/logind` 等。
- 上游这些实现可作为架构参考，但将其接入 Native 需要新增构建目标、协议绑定、PAM helper 权限边界与实机恢复方案，**本预研未链接、未编译、未复制**。

### 2.2 Native 缺口

- Wayland/C++ 侧：**无 `ext-session-lock` 协议绑定**（`native/meson.build` 仅由 `wayland-scanner` 生成 `wlr-layer-shell-unstable-v1.xml` 相关 `layer-shell.{h,c}`），无锁屏 surface、无 session lock 生命周期/故障恢复逻辑。
- 认证：无 libpam 依赖、无 PAM helper、无指纹/认证器抽象、无 `assets/pam.d` 装载路径；`native/` 当前依赖仅 `[noctalia_ui_codecs_dep, gio-unix-2.0, threads, libpulse]`。
- 会话状态：无 idle/logind 集成、无启动锁标记/会话键、无 `DesktopStandby` 等桌面退场握手、无锁屏渲染层、无启动波幕编排。
- IPC：`native/ipc_protocol.h` 的 8 条 v1 路由与 `native status/capabilities` 均无 `lock` 目标；`lock`、`unlock`、`isLocked` 全部缺失（见 [native-config-writer-ipc-prep.md](native-config-writer-ipc-prep.md) 第 4 节）。
- 登录入口：无独立 Native 登录模式；`scripts/afloat-session` 仍 `exec qs -c afloat`；无版本指针切换/单宿主互斥/回退编排。
- 会话动作：`SessionService` 仅存在于 Quick QML；Native 无 `lock/logout/suspend/reboot/shutdown` 动作面。

## 3. 平台陷阱与验证边界（只读记录）

来自 `.agents/skills/quickshell-platform-traps/references/session-lock.md`，未来 native 锁屏实现必须遵守；也解释了为何本区域不允许自动化演练：

- `WlSessionLockSurface` 内**禁止 `Repeater` 动态视觉子项**；波幕层 z 必须高于全宽不透明 body。
- 首帧必须有**不透明安全底板**；`visible` 永不为 `false`，surface 在解锁时销毁；动画起播留约 250 ms 宽限。
- 进程名 `qs`；**不要 `pkill -f quickshell`**。
- 配置热重载会留下重复/冻结锁实例（上游 issue #972 同族）；改锁屏代码必须完全重启进程/会话，不能在运行中热重载。
- 开发期保留约 10 s failsafe；`lock-test.qml` 的 5 s 自测延迟是人工探针专用。
- 锁屏时 Niri 禁止截图，所以像素级验证只能由人眼/实机 HITL 完成；客户端侧只能用探针日志 + `WAYLAND_DEBUG`。
- 认证失败/取消不能退出锁、不能释放 session lock；崩溃/升级/回退不能留下无锁桌面或半释放状态。

## 4. AC-17 ~ AC-20 差距对照

| 验收 | 要求摘要 | 当前状态 / 缺口 |
| --- | --- | --- |
| **AC-17** | 明确唯一锁拥有者及进程故障恢复边界；保留现有认证语义；`lock unlock` 不得因接口名被移植成直接解锁；日常 UI 崩溃、升级或回退不能解除锁；锁定中不交换拥有者；未确认恢复路径前不接管真实会话。 | **未开始**。唯一拥有者仍是 Quick `Lock.qml`（`WlSessionLock`）；Native 无锁屏/认证/恢复能力。故障恢复边界（锁持有进程崩溃时由谁保持黑屏/锁状态、如何认证恢复）、锁定中禁止 ownership 交换的机制均未定义。 |
| **AC-18** | 先审查、隔离交互，再由用户安排有恢复路径的专门实机检查；真实锁定/认证/休眠/注销/电源动作不进自动化；不运行 `lock-test.qml`，不擅改 PAM、自启或锁策略；未通过则保持原所有权。 | **仅只读盘点**。未运行 `lock-test.qml`，未操作真实锁定/认证/休眠/注销/电源，未修改 PAM/systemd/自启/锁策略；隔离交互方案与用户安排的实机恢复检查清单待前沿模型制定。 |
| **AC-19** | 在已授权登录窗口内同步切换版本指针、IPC 路由、快捷键生成器与登录入口；只启动一个宿主；覆盖冷登录、再登录、真实长闲置、睡眠恢复、日常外设变化后再决定默认版本；异常立即停止推广。 | **未开始**。`scripts/afloat-session`、日用 `binds.kdl`/`misc.kdl`、`Afloat/Native/mode` 仍全部走 Quick；无版本指针/单宿主互斥/快捷键生成器切换实现；所有场景尚未演练。 |
| **AC-20** | 干净环境禁用 Quick 后仍可构建并完成正常桌面工作；核对运行树、动态链接、启动脚本、插件、资源路径、外部调用与文档；无 Afloat 运行期对 qs/QML/Qt Quick 依赖；保留旧发行包/原始证据/回退说明。 | **未满足**。入口仍 `qs -c afloat`；Native 当前无锁屏/壁纸/独立登录，依赖 Noctalia codecs（以及后续壁纸/节拍所需的解码/音频依赖）；旧版 `1a72bba6` 与回退证据需在后续切换包中归档；缺少干净环境禁用 Quick 的完整构建/运行验证。 |

## 5. 交回前沿模型需先定义的状态机

1. **唯一拥有者与恢复边界**：session lock 由 Native 进程持有时，进程崩溃/被信号杀死/升级失败/回退时应由哪一层（独立 supervisor、compositor 协议行为、systemd 单元）维持锁定或安全恢复；何种情况下允许以真实认证重新取得控制；绝不能以重启 UIF 或回退版本直接解锁。
2. **认证与权限隔离**：PAM helper 是复用 Noctalia `pam_helper` 模式还是自建最小协议；helper 与主进程的 uid/文件系统/环境隔离、密码不落盘/不进日志、失败限流与 `pam_faillock` 配置兼容；`unlock` IPC 只触发认证流程而非释放锁。
3. **IPC 语义**：`lock.lock()`、`lock.unlock()`（认证入口而非直接解锁）、`lock.isLocked()` 的返回值与托管/独立模式可见性；`quit`/版本切换在锁定态下必须拒绝或延迟。
4. **登录入口切换顺序**：版本指针、`afloat-session` 默认分支、Niri 快捷键生成、`Afloat/Native/mode` 与 IPC 后端如何原子对齐；注意 `afloat-session` 的 `--launcher/--desktop` 分支当前仍强制 `AFLOAT_IPC_BACKEND=quick` 且不导出 `AFLOAT_NATIVE`，切换时须同步修改该脚本与 `afloat-ipc` 默认后端；单宿主互斥以及失败回滚到 Quick 时如何避免双锁、双 bar；在锁定中不得换 owner。
5. **验证方案**：隔离交互能覆盖哪些部分（构建、协议、状态机、失败注入），哪些必须由用户安排实机恢复路径后人工检查（真实 PAM 锁定/解锁、休眠恢复、注销/关机/重启、外设变化）。验证前不得宣布全量完成。

## 6. 本次未做与红线遵守

- 未运行 `lock-test.qml`、未设置 `AFLOAT_LOCK_SELFTEST=1`、未触碰 `AFLOAT_LOCK_WALLPAPER`。
- 未修改 `scripts/afloat-session`、`qs -c afloat` 启动路径、`~/.config/niri/binds.kdl`、`misc.kdl`、`Afloat/Native/mode`。
- 未修改 PAM、systemd、logind、自启、锁策略或 `~/.config/afloat/*`。
- 未在当前会话启动第二个实屏 `qs`；未修改宿主机真实亮度/Wi-Fi/蓝牙/通知历史。
- 未链接/复制 Noctalia `src/auth`、`src/shell/lockscreen` 等未编译代码；未新增 `ext-session-lock` 协议绑定或 PAM 依赖。
- 未执行任何真实锁定、解锁、休眠、注销或电源动作。

## 7. 只读证据索引

- `modules/lock/{Lock,LockSurface,LockBackdrop,LockActionBar,LockActionButton,OsuPasswordDot,LockSnapshot,LockContext,WallpaperClockLayout,LockGrimCapture}.qml`、`modules/lock/{LockSurfaceLogic,LockLogic,LockController,StartupLockLogic}.js`、`modules/lock/qmldir`
- `assets/pam.d/passwd`
- `services/SessionService.qml`、`services/SessionServiceLogic.js`、`services/DesktopStandby.qml`
- `lock-test.qml`（仅阅读，未运行）
- `shell.qml`（锁屏挂载与启动门控绑定）
- `scripts/afloat-session`
- `.specs/native-handoff.md`、`.specs/native-migration.md`（AC-17~20 与入口表）、`.specs/native-migration-inventory.md`
- `.agents/skills/quickshell-platform-traps/references/session-lock.md`
- `docs/native-launcher/replacement/README.md`
- 上游只读：`native-launcher/deps/noctalia/src/shell/lockscreen/lock_screen.h`、`src/auth/pam_authenticator.*`、`pam_helper_main.cpp`、`pam_helper_protocol.h`、`fingerprint_authenticator.*`、`src/shell/greeter/*`、`src/idle/*`、`src/dbus/*`
- `native/meson.build`、`native/main.cpp`、`native/ipc_protocol.h`（确认无锁屏协议绑定、无 PAM/idle/logind、无 lock IPC 路由）
