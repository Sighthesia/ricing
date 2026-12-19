# M8b · 原生锁屏动作栏与独立会话操作：挂起 / 关机 / 注销、确认与启动器电源命令

> **状态**：已实现并完成隔离验收（证据见 `docs/native-launcher/shell/session-actions.{md,txt,png}`）。在 M8 锁屏核心（`native/lock.{h,cpp}`、`ext-session-lock`、PAM helper、`lock.*` IPC）与 M7 独立桌面候选基础上，补齐独立模式剩余的会话操作与锁屏交互一致性：新增原生 `SessionActions`（`logout/suspend/reboot/shutdown`，与 Quick `SessionServiceLogic` 同命令与语义）、锁屏右下角三枚会话动作按钮（挂起/关机/注销，两步确认、Esc 取消、状态行、指针与 Tab/Enter/Space 键盘操作、不可用/在途禁用）、独立启动器内置电源命令（锁定/睡眠/重启/关机/注销，`cmd-lock` 直接锁定、`cmd-suspend` 直接执行、其余走原生确认幕布 `Confirmation`）。**不修改** `scripts/afloat-session`、`scripts/afloat-native-session`、`qs -c afloat`、`binds.kdl`、`misc.kdl`、`Afloat/Native/mode`、真实 `~/.config/afloat/*`、真实 PAM/systemd/logind 配置或宿主机电源/会话状态；不运行 `lock-test.qml`；不新增或运行自动化测试套件。隔离验证中的 `systemctl`/`loginctl` 一律用假桩，绝不触发真实挂起/重启/关机/注销。

## 1. 行为与不变量

- **命令与可用性**（对齐 Quick `SessionServiceLogic.js`）：`logout` → `loginctl terminate-session <XDG_SESSION_ID>`（无 `XDG_SESSION_ID` 时不可用）；`suspend` → `systemctl suspend`；`reboot` → `systemctl reboot`；`shutdown` → `systemctl poweroff`。同一时刻只允许一个动作在途（`execute` 在途/不可用时返回 false）；`posix_spawnp` 直接执行（不经过 shell），标准输入/输出/错误重定向到 `/dev/null`；异步 `waitpid(WNOHANG)` 回收，退出码 0 为成功；spawn 失败或非 0 退出为失败，文案「会话操作失败」，成功文案「已请求 <挂起|关机|注销|重启>」。
- **trace**：`session_action action=<id> cmd=<command line>`、`session_action_done action=<id> ok=<0|1> code=<n>`（spawn 失败 code=-1）；不记录任何密码或用户输入。
- **锁屏动作栏**（对齐 Quick `LockActionBar`/`LockActionButton`/`LockActionBarLogic`）：
  - 布局：三枚 68×48、圆角 16、间距 10 的按钮位于锁屏右下角（右边距 28，与锁控胶囊同一基线 `h - 56 - 48`），依次为挂起（`suspend.svg`）、关机（`power.svg`）、注销（`logout.svg`），22px 居中图标；正常/悬停/聚焦/待确认（粉色 `#FF66AA` 描边与图标）/不可用或在途（降低不透明度）状态。
  - 两步确认：首次点击或键盘激活仅进入「待确认」（状态行 `确认<动作>？`）；再次激活同一动作才执行；待确认时激活其他动作被忽略（不切换目标）；`Esc` 取消待确认；执行结束清空待确认。
  - 状态行位于按钮行上方右对齐：失败文案优先（错误色），其次待确认文案，其次最近一次结果文案（「已请求 …」）。
  - 指针：锁定时由 `LockScreen::pointer` 命中测试；按下/抬起在同一按钮才触发；悬停改变外观；非锁表面/准备或退出阶段忽略；锁定中桌面其余指针交互仍被阻止。
  - 键盘：仅 `Locked` 接受；`Tab`/`Shift+Tab` 在密码输入与可用且未在途的动作按钮间循环（跳过不可用/在途）；按钮聚焦时 `Enter`/`KP_Enter`/`Space` 激活按钮，其他可打印字符与 `Backspace` 仍进入密码输入；`Esc` 先取消待确认，否则把焦点还给密码输入，否则沿用原清除/取消认证语义；Ctrl/Alt/Super 组合键仍忽略。
  - 认证与解锁流程不变：动作不释放锁、不改写输入；`unlockIpc`/准备取消/请求/退出时清理待确认与焦点；退出销毁表面不影响已启动的子进程结果记录。
- **独立启动器内置命令**（仅独立 `--shell`，不改变托管模式由 Quick 下发 `commands:`/`cover:` 的路径）：
  - 注入 5 条 `cmd-lock`（锁屏 / 锁定当前会话 / `lock.svg`）、`cmd-suspend`（睡眠 / 挂起系统 / `suspend.svg`）、`cmd-reboot`（重启 / 重新启动计算机 / `reboot.svg`）、`cmd-shutdown`（关机 / 关闭计算机 / `power.svg`）、`cmd-logout`（注销 / 结束当前会话 / `logout.svg`）；分类 `system`；搜索词含中英文关键词（`lock lockscreen 锁屏 锁定 锁定屏幕`、`suspend sleep 睡眠 挂起 休眠`、`reboot restart 重启 重新启动`、`shutdown poweroff power-off 关机 关闭电源`、`logout log-out 注销 退出登录 登出`）。
  - `cmd-lock` → 关闭启动器/弹层并 `lock.request(false)`（不写启动标记）。
  - `cmd-suspend` → 直接执行 `suspend`，不经过确认幕布（与 Quick `requiresConfirmation: false` 一致），成功后关闭启动器。
  - `cmd-reboot`/`cmd-shutdown`/`cmd-logout` → 打开原生确认幕布 `Confirmation`（160px 图标块、动作名、确认/取消说明、Enter/Esc/点击），使用独立模式的默认确认样式（`确认`/`取消`/`会话操作失败`/`注销`/`已请求 注销`/`重启`/`已请求 重启`/`关机`/`已请求 关机` + 当前 `Look` 颜色）；幕布打开 250 ms 后才可确认（防误触）；确认后执行会话动作；成功 `cover_completed` 并关闭，失败 `cover_refused` 保留幕布并可在 250 ms 后重试；`Esc`/关闭面板取消并销毁幕布，不执行动作。
  - 托管模式保持不变：`cover:`/`commands:`/`armed:`/`completed:`/`refused:` 的 stdout 协议与 Quick 桥接原样保留。

## 2. 实现清单

- `native/session_actions.{h,cpp}`（新增，加入 `native/meson.build`）：`SessionActions` 命令映射/可用性/单在途/异步回收/文案/serial/`onFinished` 回调；trace 如上。
- `native/lock.{h,cpp}`：`LockScreen` 接收 `SessionActions*`；`LockSurface` 动作按钮与状态行绘制、几何命中、悬停/聚焦/待确认样式；`LockScreen::pointer` + `Impl::pointer`；`keyboard` Tab/Shift+Tab/焦点按钮键语义；`Impl` 待确认/焦点/悬停/按下/最近结果状态与 `SessionActions` 结果同步；`request`/`unlockIpc`/`unlockNow`/`onFinished` 清理状态；trace `lock_action_arm`、`lock_action_cancel`、`lock_action_run`、`lock_action_refused`。
- `native/ipc_protocol.h`：不新增路由（会话动作不暴露为可直接触发的外部 IPC；锁仍仅 `lock.lock/unlock/isLocked`）。
- `native/confirmation.h`：支持独立模式（`standalone` 标志、`onStandaloneConfirm`、`currentToken()`）：不输出 host 协议行；`draw()` 在 `armingDelay` 后自行武装；`confirm()` 调用回调而非打印 `confirmed:`；`reply()` 在独立模式 `refused:` 重新计时武装、不调用 `ask()`。
- `native/apps.{h,cpp}`：`AppIndex::setStandaloneCommands()` 注入 5 条命令；`CoverStyle` 独立默认值由 `main.cpp` 在 `Look` 更新时填充。
- `native/panel.{h,cpp}`：`Panel::sessionActions` 指针与 `coverSessionFinished(action, ok)`；`Scene::activate` 支持独立 `cmd-*`（锁定/挂起直执行/其余确认幕布）并保留托管路径；`Scene` 记录待完成动作/token 并把结果回送 `Confirmation::reply`。
- `native/main.cpp`：创建 `SessionActions`，`lock` 传入指针；独立 `--shell` 注入内置命令并在 `applyPalette`/初始化时同步确认幕布样式；`sessionActions.onFinished` 回送 `Panel::coverSessionFinished`；每轮 `sessionActions.tick()`；锁定时指针转给 `LockScreen::pointer`；面板关闭时独立处理 `builtin:cmd-lock`（请求手动锁并收起顶栏弹层）。

## 3. 隔离验证（Niri/Xvfb 1280×800，`controls-session.sh` 私有服务；假 `systemctl`/`loginctl` 桩）

假桩位于实验室临时 `PATH` 前置目录：记录参数到日志并按环境变量返回 0/非 0，绝不执行真实电源/会话命令。场景（`../lab-session/lab.py`）：

1. **锁屏动作栏与确认**：启动锁屏（`pam_permit` 夹具）→ 外层 Xvfb 截图确认三按钮与图标位于右下、与锁控同基线；点击「注销」一次 → 待确认（粉色、状态行「确认注销？」、无桩调用）；点击其他按钮 → 保持原待确认；`Esc` → 取消；再次两次点击「注销」→ 桩日志出现 `loginctl terminate-session <XDG_SESSION_ID>` → `session_action`/`session_action_done ok=1` → 状态行「已请求 注销」；点击「挂起」两次 → `systemctl suspend`；点击「关机」两次 → `systemctl poweroff`；截图覆盖待确认/结果/错误态。
2. **失败与在途**：桩返回非 0 的 `refresh`（如 `shutdown` 失败）→ 状态行「会话操作失败」、`session_action_done ok=0 code=…`；桩 `sleep` 延迟 1 s 的在途期间按钮禁用且重复激活不产生第二次调用；无 `XDG_SESSION_ID` 启动候选 → 注销按钮不可用（Tab 跳过、点击无效）。
3. **键盘操作**：`Tab` 聚焦挂起 → `Enter` 进入待确认 → `Tab` 到关机 → `Enter` 被忽略（仍待确认挂起）→ `Tab` 到注销；`Escape` 取消待确认仍保持按钮焦点；再次 `Escape` 焦点回到密码；按钮聚焦时键入密码字符仍进入密码输入、`Enter` 只在焦点按钮时触发按钮，`Tab` 回密码后再 `Enter` 用 `pam_permit` 解锁回桌面。`Backspace`/Backspace 编辑正常。
4. **独立启动器电源命令**：启动器搜索 `关机`/`shutdown` 出现命令行并截图图标/标题；`Enter` 打开确认幕布 → 250 ms 内 `Enter` 无效 → 武装后 `Enter` → 桩记录 `systemctl poweroff` → 幕布关闭、启动器关闭；`Esc` 关闭幕布不执行；`cmd-suspend` 直接执行并在 1 s 在途中显示禁用（若可见）后关闭启动器；冲突/失败路径（桩拒绝）显示「会话操作失败」并保留幕布可重试。
5. **独立启动器锁定命令**：搜索 `锁屏` → `Enter` → 面板关闭、顶栏弹层收起、`lock_request startup=0` → `lock_locked startup=0`（外层截图锁屏）→ 用 `pam_permit` 密码解锁回到桌面；`lock.isLocked` 与启动标记不变（手动锁不改写标记）。
6. **回归与门禁**：托管 Quick 回归（新增 `A-07` 等 18 项，gate rc 0、reject 0）、旧版 `1a72bba6` 兼容 6/6；M8 锁屏既有场景抽测（startup/manual/crash/rollback-locked）不得回归；`meson compile`、`check-theme-tokens.sh`、`native-inventory.py | cmp`、`git diff --check` 退出码 0；纯原生候选日志无 `ERROR`/`reject`（`lock_auth_failed`、`session_action_done ok=0` 为负路径预期 trace）。

## 4. 证据与文档

- 证据落盘 `docs/native-launcher/shell/session-actions.{md,txt,png}`，更新 `docs/native-launcher/shell/README.md` 与 `docs/native-launcher/release.md`；`.specs/native-migration.md` 的 AC-17/AC-18 保持未勾选（真实 PAM/实机检查另列清单）。
- 不在本包范围（保留已知差异并记录）：锁屏快照背景（`AFLOAT_LOCK_BACKGROUND=screenshot`/grim）、时钟自动定位、进出场波幕动画、IME 预编辑、睡眠/恢复重锁策略实拍、多输出锁屏表面实拍、真实 `systemctl/loginctl` 动作（只由实机检查清单覆盖）。

## 5. 验收摘要（隔离，R=../lab-session/runs）

- `lock-actions2` 6/6：三按钮右下与锁控同基线；首次点击注销 `lock_action_arm`、粉色待确认 + 状态行「确认注销？」、无桩调用；待确认时点关机 `lock_action_refused reason=pending`；Esc `lock_action_cancel`；二次确认注销/挂起/关机分别执行 `loginctl terminate-session session-test`、`systemctl suspend`、`systemctl poweroff`（`session_action_done ok=1 code=0`，状态行「已请求 …」）。
- `lock-fail1` 2/2：假桩 `systemctl poweroff` 退出 1 → `ok=0 code=1`、仍锁定、红色「会话操作失败」；移除失败后重试 `ok=1`（两次调用）。
- `lock-inflight2` 2/2：3 秒延迟挂起在途期间三按钮变暗，再次点挂起/关机均 `lock_action_refused reason=running`，桩仅一条 `systemctl suspend`。
- `lock-keyboard2` 4/4：Tab 聚焦挂起 → Enter 待确认；Tab 到注销 Enter 被忽略（pending）；Esc 取消待确认且保留按钮焦点，再 Esc 还焦密码；按钮聚焦时键入 `test`+Backspace+`t` 仍入密码，Tab×3 回密码补 `pass` 回车解锁成功。
- `lock-nosession1` 2/2：无 `XDG_SESSION_ID` 时注销 `reason=unavailable` 且无 `loginctl` 调用，Tab 跳过该按钮。
- `launcher-actions3` 6/6：搜索 `shutdown` 出现「关机」命令行 → 幕布 `cover_open`→`cover_armed`（+266 ms）→ Enter 确认 `systemctl poweroff` → `cover_completed`；`reboot` 幕布 Esc 关闭不执行；失败 `ok=0` → `cover_refused` 保留幕布并显示「会话操作失败」，重试成功（三次调用）；`suspend` 直接执行无幕布。
- `launcher-lock1` 3/3：搜索 `lockscreen` Enter → `builtin id=cmd-lock action=lock` → `lock_request startup=0` → `lock_locked startup=0`，启动标记不变，PAM 解锁恢复桌面。
- 锁屏回归：`lockreg-{startup 10/10, manual 6/6, crash 3/3, rollback-locked 4/4}` 全过；托管 Quick `managed-m8b` 18/18（gate rc=0、reject=0），旧版 `compat-m8b` 6/6（gate rc=0、reject=0）。
- 门禁：`meson compile`、`check-theme-tokens.sh`、`native-inventory.py | cmp`、`git diff --check` 退出码 0；候选日志无 `ERROR`/`reject`（`session_action_done ok=0`/`lock_action_refused` 为负路径预期 trace）。
