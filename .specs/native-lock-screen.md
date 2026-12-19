# M8 · 原生锁屏核心：单锁拥有者、PAM 认证边界、启动锁与 lock IPC（AC-17 / AC-18 隔离部分）

> **状态**：已实现并完成隔离验收（证据见 `docs/native-launcher/shell/lock-screen.{md,txt,png}`）。在 M7 独立桌面候选（`afloat-native --shell`、`ext-session-lock` 尚缺）基础上，为 Native 增加**唯一会话锁拥有者**与独立认证/恢复边界：用 `ext-session-lock-v1` 持有合成器锁，经独立 PAM helper 校验密码，只有认证成功才 `unlock_and_destroy`；`lock` IPC 的 `unlock` 只复位认证输入/取消准备，绝不直接释放锁；启动锁按 Niri/会话键一次性触发；进程异常/崩溃/回退不解除锁。**本轮用户已放行锁屏与登录入口**：可在候选会话入口与隔离会话内启用启动锁；日用登录入口 `scripts/afloat-session`（`--quick/--launcher/--desktop` 仍 `exec qs -c afloat`）、真实 `~/.config/niri/*`、真实 PAM/systemd/logind 配置、宿主机真实锁定/休眠/注销/电源动作仍不修改；不运行 `lock-test.qml`，不把真实密码写入仓库或日志，不新增自动化测试套件。真实认证由用户在专门实机检查中验证，本包只做隔离验证。

## 1. 目标与不变量

- **唯一锁拥有者**：独立 `--shell`（非 managed）在 `ext_session_lock_manager_v1` 可用时拥有会话锁；每输出一个 `ext_session_lock_surface_v1`。托管模式不请求锁（Quick 仍唯一拥有者，Native `lock.*` 路由按 `managed-by-quick` 拒绝）。锁状态（`Preparing`/`Locked`/`Exiting`）期间，Native 桌面入口（启动器/面板切换/顶栏交互/键盘指针/退出命令）被封锁，仅 `lock.*` 与查询路由可用。
- **认证是唯一释放路径**：密码只经 stdin 管道交给独立 `afloat-native-pam` helper 进程，helper 用 libpam（`pam_start_confdir`，默认服务 `passwd`、默认配置目录为发行包内 `assets/pam.d`）执行 `pam_authenticate` + `pam_acct_mgmt`；主进程与 helper 均不记录密码；helper 失败/超时/缺失均停留在锁定态并显示错误。`unlock_and_destroy` 仅在 helper 返回成功后调用。不存在 `lock unlock` 免认证释放后门或自测后门。
- **`lock` IPC 语义**（v1 无参路由，追加到 `ipc_protocol.h`）：
  - `lock lock` → 仅在空闲且锁可用时发起手动锁（`startup=0`），返回 `ok`；已在锁态/准备/退出或不可用返回 `error unavailable`。
  - `lock unlock` → **不释放锁**：锁定且无认证在途时清空输入与错误并返回 `ok`；准备阶段取消准备并返回 `ok`；空闲/退出或认证在途返回 `error unavailable`。
  - `lock isLocked` → 合成器已确认锁（`Locked`）返回 `ok locked`，否则 `ok unlocked`；不可用返回 `error unavailable`。
- **恢复边界（AC-17）**：
  - 锁由 Native 进程（`--shell`）持有；`preparing → locked` 之后进程崩溃、被 SIGKILL、升级或回退都不会发送 `unlock_and_destroy`：按 `ext-session-lock` 协议，合成器必须保持会话锁定（Niri/Smithay 下锁屏表面消失/黑屏），不会露出未解锁桌面。重启 UI 或回退到旧版不会自动释放锁；恢复只能由合成器策略允许的新锁客户端重新请求锁并在通过真实 PAM 后解锁（隔离环境实测 Niri 的实际行为并如实记录）。
  - 锁定中不交换拥有者：Native 在非 `Idle` 状态拒绝再次 `request()`；第二个 Native 进程被会话单宿主锁（`afloat-native-session`）拒绝；`--managed-*` 不请求锁。
  - 锁定时退出信号：`SIGTERM` 等仍允许进程退出（不阻塞系统关机），但不会释放锁（无 `unlock_and_destroy`）；IPC/旧式 `quit` 在锁态被拒绝。
- **启动锁一次性**：启动锁仅对独立 `--shell` 在启动时请求一次；会话键取 `NIRI_SOCKET`（缺省 `XDG_SESSION_ID`），写入 `$XDG_CACHE_HOME/quickshell/by-shell/<md5(config/quickshell/afloat/shell.qml)>/startup-lock-session`；标记匹配时视为同一合成器会话内的重载，跳过自动锁；`locked` 确认后原子写入标记。无锁管理器全局（服务端不支持）时记录 `lock_unavailable` 并继续桌面，不伪称已锁。
- **隔离锁屏表面**：不透明底板从首帧覆盖全输出（壁纸背景 + 暗化遮罩 + 主题底色），显示等宽大时钟（`HH:MM`）、日期（`yyyy.MM.dd`）、锁定控制胶囊（未输入为 68×48 居中，输入时展开到 ≤360×48，左侧锁图标 + 32 格静态密码胶囊，按输入字符数填充）与认证状态文案（验证中/失败原因）；输入处理只接受可打印字符、Backspace、Enter（提交）、Escape（清空/取消本地面板；认证中中止 helper），忽略 Ctrl/Alt/Super 组合键。`Locked` 前不接受密码提交，认证在途忽略重复提交。
- **登录入口**：候选登录入口 `scripts/afloat-native-session` 无需改动即由 `afloat-native --shell` 自动接管首次登录启动锁；日用 `scripts/afloat-session` 与 `qs -c afloat` 默认入口本轮保持原样（M9 正式切换另立包）。`lock-test.qml` 未运行、未修改。

## 2. 实现清单

- `native/ext-session-lock-v1.xml`：从 wayland-protocols staging 引入的协议定义（MIT）；`native/meson.build` 用 `wayland-scanner` 生成 `ext-session-lock-client-protocol.{h,c}` 并加入 `afloat-native`；`native/build.sh` 与实验构建根补齐该 XML。
- `native/pam_helper.h` + `native/pam_helper_main.cpp` → 新可执行文件 `afloat-native-pam`（链接 libpam）：二进制协议 `u8 version, u32 len, password bytes` → `u8 version, u8 status, i32 pam_rc`；服务名/配置目录由 `AFLOAT_PAM_SERVICE`（默认 `passwd`）/`AFLOAT_PAM_CONFIG_DIR`（缺省可执行文件旁 `assets/pam.d`，否则 `pam_start` 系统目录）决定；密码只在栈上短暂存在并清零；重复 prompt 拒绝；`PAM_PROMPT_ECHO_ON` 返回空串；`pam_acct_mgmt` 的 `PAM_AUTHINFO_UNAVAIL`/`PAM_CRED_INSUFFICIENT` 不否决身份已证明的解锁；`pam_setcred(PAM_REFRESH_CRED)` 失败不否决。
- `native/lock.{h,cpp}`：`SessionLockExtension : WaylandExtension` 绑定 `ext_session_lock_manager_v1`；`LockScreen` 状态机 `Idle → Preparing → Locked → Exiting → Idle`，管理每输出 `LockSurface : Surface`（首帧不透明、`ext_session_lock_surface_v1` configure/ack）、`locked`/`finished` 事件、`unlock_and_destroy`、输出增删同步、启动锁标记与时间/输入/认证状态、helper 异步执行（poll fd、30 s 超时、PID 回收、路径 `AFLOAT_PAM_HELPER` 或可执行文件旁 `afloat-native-pam`）、场景节点（主题底板/壁纸图/遮罩/时钟/日期/胶囊/锁图标/错误行）。trace：`lock_request startup=… outputs=…`、`lock_locked startup=… outputs=…`、`lock_finished state=… locked_event=…`、`lock_unlocked`、`lock_unavailable`、`lock_startup_skipped reason=…`、`lock_auth_start`、`lock_auth_failed status=… pam_rc=…`、`lock_auth_timeout`、`lock_auth_failed reason=helper_missing|spawn`、`lock_input_clear`、`lock_unlock_refused`。
- `native/main.cpp`：独立 `--shell` 创建 `LockScreen`，启动时尝试启动锁；`handleIpc` 加 `lock.*`；锁态阻止 launch/旧式控制/`quit`、把键盘事件交给 `LockScreen`、屏蔽桌面指针；`poll` 纳入 `authFd` 与 `timeoutMs`，每轮 `tick()`；输出变化调用 `syncOutputs`；`--shell` 退出前正常销毁锁表面（不释放已锁定锁除非已认证）。同步壁纸/明暗/主题色到锁屏表面。
- `native/ipc_protocol.h`：新增 `lock.lock`、`lock.unlock`、`lock.isLocked`（routes 23 → 26）。
- `native/release.py`：发行包补充 `afloat-native-pam`（含 `.NEEDED`）与 `assets/pam.d`；`deploy.py` 无需改（仍校验 SHA256SUMS，新文件可选）。`scripts/afloat-native-session`、`scripts/afloat-session` 不改。

## 3. 隔离验证（AC-18 先审查、隔离交互）

隔离 Niri/Xvfb + 私有 Xvfb 外层捕获（锁屏时合成器禁止 screencopy，故用外层 Xvfb 截图并亲自查看）；私有 PAM 配置目录用 `pam_permit.so`/`pam_deny.so` 夹具，不触碰真实密码/PAM 配置；候选入口仍仅隔离会话可用。

1. **启动锁与界面**：无标记启动候选 → `lock_request startup=1` → `lock_locked`；外层截图为锁屏（不透明覆盖，无桌面顶栏）；标记文件写入会话键；`native status`=desktop、`lock isLocked`=`ok locked`；时钟/密码胶囊清晰可读；1.25× 锁屏完整覆盖。
2. **认证失败与 IPC 语义**：`pam_deny` 配置下输入密码回车 → `lock_auth_start` → `lock_auth_failed status=1`；仍 `locked`，显示失败文案，`afloat-native-ipc lock unlock` 返回 `ok` 且仍 `locked`（只清输入/错误）；日志无密码明文；锁态 `island toggle` 等桌面 IPC 被拒绝。
3. **认证成功**：`pam_permit` 配置下输入测试密码回车 → helper 成功 → `lock_unlocked`、`isLocked`=`ok unlocked`；外层截图回到桌面（顶栏/壁纸恢复）；桌面启动器 IPC 再次可用；helper 进程退出无残留。
4. **手动锁与恢复边界**：空闲 `lock lock` → `lock_locked`（`startup=0`）；`lock unlock` 不释放；认证后恢复。锁定中 SIGKILL Native → 外层截图保持锁屏/黑屏（不露出桌面）、IPC 断开、启动新候选尝试 `lock lock` 观察 Niri 的接管/拒绝行为并记录；认证成功后才恢复。
5. **启动锁标记**：同一 Niri 会话内重启候选（标记匹配）→ `lock_startup_skipped reason=marker` 直接进桌面；标记为旧会话键时重新锁屏并覆盖标记；`AFLOAT_PAM_HELPER` 缺失时认证失败并保持锁定。
6. **回归与门禁**：托管 Quick 回归 17/17（lock 路由 `managed-by-quick`、gate rc 0、reject 0）、旧版 `1a72bba6` 兼容 6/6；`meson compile`、`check-theme-tokens.sh`、`native-inventory.py | cmp`、`git diff --check` 均退出码 0；纯原生候选日志无 `ERROR`/`failed`/`reject`。

## 4. 证据与文档

- 已落盘 `docs/native-launcher/shell/lock-screen.{md,txt,png}`，更新 `docs/native-launcher/shell/README.md` 与 `docs/native-launcher/release.md`，补记 `.specs/native-migration-inventory.md` 中 M7 新增的 `scripts/afloat-native-session`；`.specs/native-migration.md` 的 AC-17/AC-18 保持未勾选，待用户安排真实 PAM/实机恢复路径检查。
- 本轮未覆盖（不据此勾 AC）：真实 PAM/faillock 认证、真实 Faillock 计数与锁定策略、指纹、会话菜单/动作（logout/suspend/reboot/shutdown）、抓屏快照背景、退出/进入波幕动画、输入法预编辑、睡眠/恢复与输出断电回退、多输出锁屏表面实拍、真实实屏与锁屏像素级对齐；以上留待后续 M8 工作包与用户实机检查。

## 5. 验收摘要（隔离，R=lab-lock/runs）

- `startup-final` 10/10：`lock_request startup=1` → `lock_locked`、不透明锁屏（外层 Xvfb 实拍，无顶栏泄漏）、标记写入 `NIRI_SOCKET`、`lock.isLocked`=`locked`、能力含 3 条 lock 路由、锁态 `island toggle` 被 `ipc_refused reason=locked` 拒绝（rc=76）、`pam_permit` 输入密码 → `lock_auth_start` → `lock_unlocked` → 桌面与启动器恢复、日志无密码。
- `deny-final` 5/5：`pam_deny` → `lock_auth_failed status=1 pam_rc=7` 仍锁定并显示失败文案（实拍）；`lock.unlock` 仅 `lock_input_clear reason=unlock_ipc` 返回 `ok` 仍锁定；重复 `lock.lock` rc=76。
- `manual-final` 6/6：标记匹配跳过启动锁；`lock.lock` → `lock_locked startup=0`（实拍）；`lock.unlock` 不释放；认证后恢复桌面；空闲 `lock.unlock` rc=76；手动锁不改标记。
- `marker-final` 3/3：新会话锁屏写标记；同会话重启 `lock_startup_skipped reason=marker` 直接桌面；旧会话标记重新锁屏并覆盖。
- `helper-missing-final` 2/2：`lock_auth_failed reason=helper_missing` 失败关闭并保持锁定（实拍），无密码日志。
- `cancel-final2` 1/1：首帧已提交后 `lock.unlock` → `lock_unlock_refused reason=committed`（rc=76）并保持锁定，认证后才解锁；未提交前取消准备分支在 Niri 时序下未命中，如实记录。
- `crash-final` 3/3：SIGKILL 锁拥有者 → `candidate_exit code=137 signal=9`，外层保持空白锁定无桌面泄漏，IPC rc=69；同会话重启被标记跳过启动锁但会话仍锁定，新客户端 `lock.lock` 被 Niri 接受（`lock_locked startup=0`，记为该策略下恢复路径）后仍需 PAM 解锁。
- `rollback-locked-final` 4/4：锁定中切到旧版 `1a72bba6-6cf31aa4` 并启动，旧版无 `lock_request`/`lock_unlocked` 且外层保持空白锁定（亮像素 51）；装回候选后重新 `lock_locked`（实拍）并认证恢复桌面（实拍）。
- `scale-final` 2/2：1.25× `lock_layout w=1024 h=640` 全输出覆盖、解锁回桌面（实拍）。
- `managed-m8` 18/18：托管 Quick 回归（原 17 项保持，新增 `A-07` 托管不请求锁且 lock 路由返回 `managed-by-quick`，gate rc=0、reject 0）；`compat-m8` 6/6（旧版兼容，gate rc=0、reject 0）。
- 门禁：`meson compile`、`check-theme-tokens.sh`、`native-inventory.py | cmp`、`git diff --check` 退出码均为 0；`test_pam.py` rc=0（permit/deny/缺目录/带参调用）；候选日志无 `ERROR`/`reject` 与意外失败（`lock_auth_failed` 为负路径预期 trace）。
- `native/release.py` 已打包 `afloat-native-pam`（含 `.NEEDED`）与 `assets/pam.d`；真实发行包构建退出码 0（`VERSION` `afloat=1a485f73…`，包里含 `afloat-native-pam.NEEDED`=`libpam.so.0` 等 4 项与 `assets/pam.d/passwd`）；真实 PAM 配置与实机锁屏按上节留待专门检查。
