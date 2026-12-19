# M8b 原生锁屏动作栏与独立会话操作验证记录

对应规格：[`.specs/native-session-actions.md`](../../../.specs/native-session-actions.md)（M8 锁屏/会话操作补齐的隔离验证；总计划 AC-17/AC-18 仍待实机检查，见 `../lock-real-check-checklist.md` 与 `real-check/README.md`）。

## 验证环境与命令

- 隔离 Niri/Xvfb（1280×800，1×），私有 `controls-session.sh`，完全隔离的 `HOME`/XDG、`-c afloat` 私有桶与私有 Niri 配置；候选经 `scripts/afloat-native-session` 从临时发布根启动，`pam_allow` 夹具解锁。
- **假桩**：实验室在 `PATH` 前置目录生成 `systemctl` 与 `loginctl` 假脚本，只向 `fake.log` 记录 argv 并按控制文件退出 0/1 或延迟，**绝不执行真实挂起/重启/关机/注销**；`XDG_SESSION_ID=session-test` 仅用于核对 `loginctl terminate-session` 参数。未触碰真实会话、PAM/systemd/logind 配置、宿主机电源状态、`~/.config/afloat/*`、`scripts/afloat-session`、`scripts/afloat-native-session`、`binds.kdl`、`misc.kdl`、`Afloat/Native/mode`；未运行 `lock-test.qml`；未新增或运行自动化测试套件。
- 新增 `native/session_actions.{h,cpp}`；修改 `native/{lock.h,lock.cpp,confirmation.h,apps.h,apps.cpp,panel.h,panel.cpp,main.cpp,meson.build}`。`native/ipc_protocol.h` 未新增路由（会话动作不暴露为外部 IPC）。
- 实验室脚本位于 `../lab-session/`（`lab.py`、`sheet.py`，未入库）；所有关键截图由外层 Xvfb `import -window root` 或 `grim` 捕获并逐张查看。

```bash
cd source && source ../env.sh && meson compile -C ../neon-build/build -j 2

# 场景：lock-actions | lock-fail | lock-inflight | lock-keyboard | lock-nosession | launcher-actions | launcher-lock
env PATH=/usr/bin:/bin:/usr/local/bin:$PATH \
  PYTHONPATH=/home/Sighthesia/.local/lib/python3.14/site-packages \
  scripts/isolated-session.sh scripts/isolated-niri-run.sh --command \
  scripts/native-lab/controls-session.sh /usr/bin/python3 ../lab-session/lab.py <scenario> <fresh-outdir>
```

## 验收结果

- **锁屏动作栏与确认（`runs/lock-actions2`，6/6）**：
  - 布局与实拍：锁屏右下出现三枚 68×48 圆角按钮（挂起 `suspend.svg`、关机 `power.svg`、注销 `logout.svg`），与居中锁控胶囊同一基线、右边距 28；图标 22px 居中。
  - 首次点击注销：`lock_action_arm action=logout`，按钮粉色描边/图标、状态行「确认注销？」，假桩无调用；待确认时点击关机：`lock_action_refused action=shutdown reason=pending`，仍保持注销待确认；`Escape` → `lock_action_cancel`，无调用。
  - 再次点击注销两次：`lock_action_run action=logout ok=1` → `session_action action=logout cmd=loginctl terminate-session session-test pid=…` → `session_action_done action=logout ok=1 code=0`，假桩日志恰为 `loginctl terminate-session session-test`，状态行「已请求 注销」。
  - 挂起两次确认 → `systemctl suspend`、`ok=1`；关机两次确认 → `systemctl poweroff`、`ok=1`；各步实拍见拼图。
- **失败与重试（`runs/lock-fail1`，2/2）**：假桩 `systemctl-poweroff` 退出 1 → `session_action_done action=shutdown ok=0 code=1`，仍 `locked`，状态行红色「会话操作失败」；移除失败条件后再次确认 → `ok=1 code=0`，假桩共两次 `systemctl poweroff`（一败一成），界面恢复结果文案。
- **单在途与禁用（`runs/lock-inflight2`，2/2）**：假桩 `systemctl-suspend` 延迟 3 s；确认挂起后在途期间三按钮降低不透明度，再次点击挂起/关机分别记录 `lock_action_refused action=suspend reason=running` 与 `lock_action_refused action=shutdown reason=running`；等待完成 `ok=1`，假桩日志仅一条 `systemctl suspend`。
- **键盘操作（`runs/lock-keyboard2`，4/4）**：
  - `Tab` 聚焦挂起（边框高亮，实拍）→ `Enter`：`lock_action_arm action=suspend`，无调用；`Tab`×2 聚焦注销，`Enter`：`lock_action_refused action=logout reason=pending`；`Escape`：`lock_action_cancel` 且焦点仍在按钮（实拍）；再 `Escape` 把焦点还给密码输入。
  - 焦点在挂起按钮时键入 `test`、`BackSpace`、`t`：字符与退格仍进入密码输入（胶囊展开 4 格，实拍）；`Tab`×3 回到密码后补 `pass`、`Return` → `lock_unlocked outputs=1`（证明输入确为 `testpass`），假桩无调用。
- **无 `XDG_SESSION_ID` 的注销不可用（`runs/lock-nosession1`，2/2）**：启动候选时移除 `XDG_SESSION_ID`；注销按钮不定亮、点击记录 `lock_action_refused action=logout reason=unavailable` 两次且假桩无 `loginctl`；`Tab`×3 跳过注销回到密码（无新的 logout 拒绝），输入密码仍可解锁。
- **独立启动器会话命令（`runs/launcher-actions3`，6/6）**：
  - 搜索 `shutdown` 命中注入的「关机 / 关闭计算机」行（系统分类、power 图标，实拍）；`Enter` 打开原生 `Confirmation` 幕布（160px 图标块、标题「关机」、底部 `Enter 确认 / Esc 取消`，实拍）；`cover_open`（t）→ `cover_armed`（t+266 ms）→ 确认 `cover_answer` → `session_action action=shutdown cmd=systemctl poweroff` → `session_action_done action=shutdown ok=1 code=0` → `cover_completed` → `cover_close`。
  - 搜索 `reboot` → 幕布 → `cover_armed` 后 `Escape`：`cover_close`，无 `cover_answer`、假桩无 `systemctl reboot`。
  - 搜索 `shutdown` + 假桩失败：`cover_answer` → `session_action_done action=shutdown ok=0 code=1` → `cover_refused`，幕布保留并显示红色「会话操作失败」（实拍）；移除失败条件、重新武装后再次 `Enter` → `ok=1`、`cover_completed`（假桩三次调用：首次成功、失败、重试成功）。
  - 搜索 `suspend` → `Enter`：`session_action action=suspend cmd=systemctl suspend` 直接执行（无 `cover_open`）、`builtin id=cmd-suspend action=suspend`、`ok=1`，启动器关闭回到桌面（实拍）。
- **独立启动器锁定（`runs/launcher-lock1`，3/3）**：搜索 `lockscreen` 命中「锁屏」命令（实拍）；`Enter` → `builtin id=cmd-lock action=lock` → `lock_request startup=0` → `lock_locked startup=0`（外层实拍锁屏，含三枚会话按钮），`lock.isLocked`=`locked`，启动标记未被手动锁改写；输入密码解锁后 `lock_unlocked`、`isLocked`=`unlocked`、桌面恢复（实拍）。
- **锁屏既有场景回归**：`../lab-session/runs/lockreg-{startup,manual,crash,rollback-locked}` 在加入动作栏后全部通过（startup 10/10、manual 6/6、crash 3/3、rollback-locked 4/4；含 SIGKILL 保持锁定、回退旧版不自解锁、新版本重取锁后仍需 PAM）。
- **托管/旧版回归**：`../lab-m7/runs/managed-m8b` **18/18**（含 `A-07` 托管不请求锁且 lock 路由 `managed-by-quick`，gate rc=0、reject=0）；`compat-m8b` **6/6**（旧版 `1a72bba6`，gate rc=0、reject=0）。托管路径 `cover:`/`commands:`/`armed:`/`completed:`/`refused:` 协议保持原样（`Confirmation` 仅新增独立模式分支，默认 `standalone=false`）。
- **门禁**：`meson compile`、`check-theme-tokens.sh`、`native-inventory.py | cmp`、`git diff --check` 退出码 0；候选日志无 `ERROR`/`reject`（`lock_auth_failed`、`session_action_done ok=0`、`lock_action_refused` 为负路径预期 trace）。

![M8b 锁屏动作栏、确认、失败/在途、键盘操作与独立启动器会话命令](session-actions.png)

上起：锁屏三按钮动作栏 → 首次点击进入确认（粉色 + 状态行）；二次确认注销 → 关机完成；失败显示「会话操作失败」→ 在途禁用三按钮；Tab 聚焦挂起 → 按钮聚焦时仍可输入密码；无 `XDG_SESSION_ID` 注销禁用 → 启动器搜索 shutdown；关机确认幕布 → 失败保留并可重试。完整检查行与 trace 见 [`session-actions.txt`](session-actions.txt)。

## 已知边界

- 所有会话动作均使用假桩验证命令拼写、单在途、成功/失败/重试与界面状态；真实 `systemctl suspend/reboot/poweroff` 与 `loginctl terminate-session` 只在实机检查清单中由检查者执行（涉真实挂起/注销/电源，不放进自动化）。
- 确认幕布仅支持独立启动器中的 `cmd-reboot`/`cmd-shutdown`/`cmd-logout`；`cmd-suspend` 与 `cmd-lock` 与 Quick 一致不走确认幕布（直接执行/直接锁定）。按钮文案当前为中文（与原生锁屏既有中文状态文案一致），未接入 Quick 的完整 i18n 字符串表。
- 动作栏不提供「重启」按钮（与 Quick `LockActionBarLogic` 一致：锁屏仅挂起/关机/注销；重启在启动器命令中提供）。
- 未覆盖同包外项目：锁屏快照背景（`AFLOAT_LOCK_BACKGROUND=screenshot`/grim）、时钟自动定位、进出场波幕动画、IME 预编辑、睡眠/恢复重锁策略实拍、多输出锁屏表面实拍、真实 PAM/`pam_faillock`（见实机检查清单）。
