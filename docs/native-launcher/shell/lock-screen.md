# M8 原生锁屏核心：单锁拥有者、PAM 认证边界、启动锁与恢复验证记录

对应规格：[`.specs/native-lock-screen.md`](../../../.specs/native-lock-screen.md)（AC-17 / AC-18 的隔离验证；总计划中的 AC-17/AC-18 保持未勾选，待用户安排真实 PAM、真实锁屏与登录入口的专门实机检查）。

## 验证环境与命令

- 隔离 Niri/Xvfb（1280×800，1×；缩放场景 1.25×），私有 `controls-session.sh` 仅启动私有 PipeWire/托盘夹具；完全隔离的 `HOME`/XDG、`-c afloat` 私有配置桶与私有 `$HOME/.config/niri/config.kdl`。未改动真实 `~/.config/niri/*`、真实 PAM/systemd/logind 配置、真实 `~/.config/afloat/*`、日用启动入口 `scripts/afloat-session` / `qs -c afloat` / `binds.kdl` / `misc.kdl` / `Afloat/Native/mode`；未运行或修改 `lock-test.qml`；未把真实密码写入仓库或日志；未新增或运行任何自动化测试套件。
- 私有 PAM 配置目录夹具 `../lab-lock/pam-allow`（`pam_permit.so`）与 `../lab-lock/pam-deny`（`pam_deny.so`）经 `AFLOAT_PAM_CONFIG_DIR` 传入；测试密码只出现在实验室内存与 stdin 管道，日志断言不含明文。锁屏期间合成器禁止 screencopy，所有锁屏画面用外层 Xvfb `import -window root` 捕获并逐张查看。
- 新增 `native/ext-session-lock-v1.xml`（wayland-protocols staging 协议定义）、`native/pam_helper.h`、`native/pam_helper_main.cpp`（新可执行文件 `afloat-native-pam`，链接 libpam）、`native/lock.{h,cpp}`；修改 `native/{main.cpp,ipc_protocol.h,meson.build,build.sh,release.py}`。`scripts/afloat-session`、`scripts/afloat-native-session` 与默认入口未改。
- 协议与路由：`SessionLockExtension` 绑定 `ext_session_lock_manager_v1`（`ext-session-lock-v1.xml` 经 `wayland-scanner` 生成 client header/private-code）；`ipc_protocol.h` 路由 23 → 26，追加 `lock.lock`、`lock.unlock`、`lock.isLocked`。`native/release.py` 发行包补充 `afloat-native-pam`（含 `.NEEDED`）与 `assets/pam.d`。
- 实验室脚本位于 `../lab-lock/`（`lab.py` 场景 `startup|deny|manual|marker|helper-missing|cancel|crash|rollback-locked|scale`、`test_pam.py`、`sheet.py`，未入库）。`xdotool` 向私有 Niri 窗口真实键入密码/回车，`grim`/外层 `import` 截图并逐张查看。

```bash
cd source && source ../env.sh && meson compile -C ../neon-build/build -j 2
/usr/bin/python3 ../lab-lock/test_pam.py ../neon-build/build/afloat-native-pam

# 锁屏隔离场景（fresh 输出目录；scale 加 AFLOAT_LAB_SCALE=1.25）
env PATH=/usr/bin:/bin:/usr/local/bin:$PATH \
  PYTHONPATH=/home/Sighthesia/.local/lib/python3.14/site-packages \
  scripts/isolated-session.sh scripts/isolated-niri-run.sh --command \
  scripts/native-lab/controls-session.sh /usr/bin/python3 ../lab-lock/lab.py <scenario> <fresh-outdir>

# 托管 Quick 与旧版兼容回归（同包复核）
env ... AFLOAT_NATIVE=$(realpath ../neon-build/build/afloat-native) \
  scripts/isolated-session.sh scripts/isolated-niri-run.sh --command \
  /usr/bin/python3 ../lab-handoff/lab.py managed <fresh-outdir>
env ... AFLOAT_NATIVE=$(realpath ../artifacts/launcher-1a72bba6/afloat-native) \
  scripts/isolated-session.sh scripts/isolated-niri-run.sh --command \
  /usr/bin/python3 ../lab-handoff/lab.py compat <fresh-outdir>
```

## 验收结果

- **PAM helper 协议夹具（`test_pam.py`，rc=0）**：`pam_allow` 下返回 `(version=0, status=1, pam_rc=0)`（`allow` 与空密码），`pam_deny` 下返回 `status=1 pam_rc=7`（含非 ASCII 输入），缺失配置目录返回 `status=3 pam_rc=26`，带参数调用退出 `2`。密码只在栈上短暂存在并清零，重复 prompt 拒绝。
- **启动锁与界面（`runs/startup-final`，10/10）**：
  - 无标记启动：`lock_output_added output=winit total=1` → `lock_request startup=1 outputs=1` → `lock_layout w=1280 h=800 time=180x73 cw=68 cy=696 wp=1` → `lock_locked startup=1 outputs=1`；外层截图为不透明锁屏（壁纸 + 暗化遮罩 + 等宽大时钟 `21:02`、日期 `2026.12.19`、底部居中 68×48 锁图标胶囊），无桌面顶栏泄漏（00 实拍）。
  - 启动标记写入 `$XDG_CACHE_HOME/quickshell/by-shell/<md5(shell.qml)>/startup-lock-session`，内容为 `NIRI_SOCKET`；`lock isLocked`=`ok locked`，`native status` 仍为 `desktop`，能力串包含 `lock.lock`、`lock.unlock`、`lock.isLocked`。
  - 锁态桌面 IPC 被拒绝：`ipc_refused reason=locked command=island.toggle`，客户端 rc=76 `afloat-native-ipc: error locked`。
  - `pam_allow` 下键入测试密码回车：`lock_auth_start wrote=1` → helper 返回成功 → `lock_unlocked outputs=1`；外层截图回到桌面，`lock isLocked`=`ok unlocked`，`island toggle` 重新可用（02/03 实拍）；日志无密码明文。
- **认证失败与 IPC 语义（`runs/deny-final`，5/5）**：`pam_deny` 下输入密码 → `lock_auth_start wrote=1` → `lock_auth_failed status=1 pam_rc=7`；仍为 `locked`，锁屏胶囊上方显示红色「认证失败，请重试」（01 实拍）。`lock.unlock` 返回 `ok`，trace 仅 `lock_input_clear reason=unlock_ipc`，`isLocked` 仍 `locked`（02 实拍）；锁态重复 `lock.lock` 返回 rc=76 `error unavailable`；日志无密码明文。
- **手动锁与启动标记（`runs/manual-final`，6/6；`runs/marker-final`，3/3）**：同会话标记匹配时 `lock_startup_skipped reason=marker` 直接进桌面；`lock.lock` 触发 `lock_request startup=0` → `lock_locked startup=0`（01 实拍），`lock.unlock` 只清输入并保持锁定（02 实拍），认证通过后 `lock_unlocked` 恢复桌面（03 实拍）；空闲时 `lock.unlock` 返回 rc=76 `error unavailable`；手动锁不改写启动标记。`marker-final`：新会话首次启动锁屏并写标记；同会话重启 `reason=marker` 跳过自动锁（00 实拍桌面）；把标记改为旧会话键后重新 `lock_request startup=1` → `lock_locked` 并覆盖为新 `NIRI_SOCKET`（01 实拍）。
- **准备阶段 `lock unlock`（`runs/cancel-final2`，1/1）**：`lock lock` 后 5 ms 调用 `lock.unlock` 时锁屏首帧已提交（`lock_layout` 已发生），trace 为 `lock_unlock_refused reason=committed`、客户端 rc=76，随后仍收到 `lock_locked startup=0`，认证通过后才 `lock_unlocked`。代码中「未提交前取消准备并回到 Idle」的分支在本次 Niri 时序下窗口过短未能命中，如实记录为拒绝并保持锁定。
- **helper 缺失失败关闭（`runs/helper-missing-final`，2/2）**：`AFLOAT_PAM_HELPER=/nonexistent/afloat-native-pam` 下提交密码 → `lock_auth_failed reason=helper_missing`，仍 `locked`，胶囊上方显示「认证服务不可用」（00 实拍），日志无密码明文。
- **崩溃恢复边界（`runs/crash-final`，3/3）**：锁屏 `lock_locked startup=1` 后 SIGKILL 原生进程，监督进程记录 `candidate_exit code=137 signal=9`；外层截图为合成器空白锁定画面，无桌面/顶栏泄漏（01 实拍），IPC 连接拒绝（rc=69 `unavailable: Connection refused`）。同一 runtime 重启候选：`lock_startup_skipped reason=marker`，但合成器仍保持会话锁定，新候选的桌面图层不可见（02 与 01 画面一致）；再次 `lock.lock` 被 Niri 接受（`lock_request startup=0` → `lock_locked startup=0`，即 Niri 策略允许旧锁拥有者死亡后由新锁客户端重新请求锁，而非拒绝并回 `lock_finished`），认证通过后才 `lock_unlocked` 回到桌面（03/04 实拍）。进程退出路径（`~Impl` 只丢弃代理）不发送 `unlock_and_destroy`；SIGTERM 同样不释放锁。
- **回退边界（`runs/rollback-locked-final`，4/4）**：锁定中 SIGKILL 锁拥有者后，用 `deploy.py install` 把 `current` 切到旧版 `1a72bba6-6cf31aa4`（`previous=f63fd491-69ea7458`），以 `scripts/afloat-native-session` 启动旧版：旧版日志无 `lock_request`/`lock_unlocked`，外层输出保持空白锁定（亮像素 51 < 500，01 实拍无桌面泄漏）；装回候选并启动后再次 `lock.lock` → `lock_locked`（02 实拍重新显示原生锁屏），认证通过后 `lock_unlocked` 恢复桌面（03 实拍）。回退或升级不会解除合成器锁。
- **1.25× 缩放（`runs/scale-final`，2/2）**：`lock_layout w=1024 h=640 time=180x73 cw=68 cy=536 wp=1`，锁屏完整覆盖输出且时钟/胶囊未裁切（00 实拍），解锁后回到桌面（01 实拍）。
- **同包回归**：托管 Quick 宿主 `../lab-m7/runs/managed-m8` **18/18**——原有 17 项（settings/layout `config-lease:2` 租约与写回、gate `check-shell --all` rc=0、宿主 reject=0）不变，新增 `A-07`：托管 Native 不请求会话锁（无 `lock_request`），`afloat-native-ipc lock isLocked` 返回 rc=76 `error managed-by-quick`。旧版 `1a72bba6` `../lab-m7/runs/compat-m8` **6/6**（仍走旧 `adjust:` 路径、无 v2 租约、gate rc=0、reject=0）。
- **门禁**：`meson compile -C ../neon-build/build -j 2` 退出码 0；`bash scripts/check-theme-tokens.sh` 退出码 0；`python3 scripts/native-inventory.py | cmp - .specs/native-migration-inventory.md` 退出码 0（补记 M7 新增的 `scripts/afloat-native-session`）；`git diff --check` 退出码 0。纯原生候选各场景日志无 `ERROR`/`reject`、无意外失败（`event=index ... failed=0` 是索引成功计数；`lock_auth_failed` 是 `deny`/`helper-missing` 场景的预期负路径 trace）。

![M8 原生锁屏：启动锁、密码胶囊、认证失败/成功、手动锁、崩溃与回退边界、PAM 缺失、启动标记与 1.25×](lock-screen.png)

上起：首次登录锁屏（无顶栏泄漏）→ 输入密码胶囊展开；认证失败保持锁定 → PAM 通过后回到桌面；手动 `lock lock` → 认证后桌面恢复；锁定中 SIGKILL 保持黑屏 → 回退旧版 `1a72bba6` 仍保持锁定；新版本重新接管锁屏 → PAM helper 缺失失败关闭；同会话重载跳过自动锁 → 1.25× 锁屏。完整检查行与 trace 见 [`lock-screen.txt`](lock-screen.txt)。

## 已知边界

- 本包只完成隔离验证，未触碰真实 PAM/faillock 认证、真实指纹、真实休眠/锁屏像素级对齐或实屏硬件；`lock-test.qml` 未运行。总计划 AC-17/AC-18 保持未勾选，真实锁定、认证与恢复路径需用户安排专门实机检查。
- 锁屏表面当前为本包定义的简洁版式（壁纸 + 遮罩 + 时钟/日期 + 锁图标胶囊 + 32 格静态掩码 + 状态行，跟随明暗/顶栏配色/壁纸配置）；尚未复刻 Quick 的时钟定位选项、抓屏快照背景、退出/进入波幕动画、输入法预编辑、唤醒/输出断电后的重新锁定策略、多输出锁屏表面与输出热插拔实拍、以及 `SessionService` 的注销/休眠/重启/关机确认菜单。
- `cancel` 场景中 Niri 在首帧提交后很快确认锁定，未能实测「未提交前取消准备」分支；该分支已在代码中实现，实际压力下表现为 `lock_unlock_refused reason=committed` 且客户端 rc=76。
- **发行包构建**：`/usr/bin/python3 native/release.py ../../native-launcher/deps/noctalia <stage> <dest>` 退出码 0；产物含 `afloat-native`、`afloat-native-ipc`、`afloat-native-pam`（`afloat-native-pam.NEEDED` 为 `libpam.so.0`、`libstdc++.so.6`、`libgcc_s.so.1`、`libc.so.6`）、`assets/pam.d/passwd`、`VERSION`（`afloat=1a485f73…`）与 `SHA256SUMS`。隔离实验室的 bundle 与发行包目录布局一致（`afloat-native-pam` 与 `assets/pam.d` 同级于 `afloat-native`）；真实 PAM 配置的最终验证随实机检查一并确认。
