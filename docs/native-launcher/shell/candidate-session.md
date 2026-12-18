# M7 独立桌面候选：独立会话入口、配置直写、全屏与发布回退验证记录

对应规格：[`.specs/native-desktop-candidate.md`](../../../.specs/native-desktop-candidate.md)（AC-15 / AC-16 的隔离候选验证；总计划中的 AC-15/AC-16 保持未勾选，待真实锁屏与实机验证）。

## 验证环境与命令

- 隔离 Niri/Xvfb（1280×800，1×；缩放场景 1.25×）与隔离 KWin 虚拟双输出（`kwin_wayland --virtual --output-count 2`，各 1024×640，AMD radeonsi）；私有 D-Bus/PipeWire/MPRIS/托盘夹具，完全隔离的 `HOME`/XDG 与 `-c afloat` 私有配置桶。未触碰真实 `~/.config/afloat/*`、日用启动入口（`scripts/afloat-session`、`qs -c afloat`、`binds.kdl`、`misc.kdl`、`Afloat/Native/mode`）、`lock-test.qml`、宿主机硬件/音频，未启动第二个实屏 `qs`，未把真实剪贴板或凭据写入仓库或日志。
- 新增 `scripts/afloat-native-session`、`native/deploy.py`（均仅隔离会话使用）、`native/standalone_prefs.{h,cpp}`；修改 `native/{apps.h,apps.cpp,bar.h,bar.cpp,controls.h,controls.cpp,ipc_protocol.h,main.cpp,meson.build,niri.h,niri.cpp,notices.h,notices.cpp,panel.h,preferences.cpp}`。`scripts/afloat-ipc`、`scripts/afloat-session` 与默认入口未改。
- 候选入口把发布根 `mode/current` 解析为 `releases/<id>/afloat-native --shell`，生成 `~/.config/niri/afloat-hotkeys.kdl`（`environment` + 四条 spawn + overview-backdrop `layer-rule`）并在 `config.kdl` 缺失 include 时追加。种子 `settings.json` 为 Quick 完整默认域 + 末尾 `unknownTopLevel`/`hugeNumber`（1234567890123456789）；`layout.json` 为 11 条 widgets（含禁用 `divider:0` 及 `unknownEntryField`/`unknownModelField`/`unknownTopLayout`）；`launcher.json` 含 `unknownRail`。
- 实验室脚本位于 `../lab-m7/`（`lab.py`、`multioutput.py`、`late_sni.py`、`sheet.py`，未入库）。`xdotool` 真实键入筛选/方向键/右键与点击菜单项，`grim` 截图并逐张查看。全程未新增或运行任何自动化测试套件。

```bash
cd source && source ../env.sh && meson compile -C ../neon-build/build -j 2

# 候选主场景（C1/C2/C3/C5）、缩放、重连、闲置、崩溃、回退、依赖晚到、自动隐藏开关
env PATH=/usr/bin:/bin:/usr/local/bin:$PATH \
  PYTHONPATH=/home/Sighthesia/.local/lib/python3.14/site-packages \
  scripts/isolated-session.sh scripts/isolated-niri-run.sh --command \
  scripts/native-lab/controls-session.sh /usr/bin/python3 ../lab-m7/lab.py <scenario> <fresh-outdir>
# scenario: candidate | scale | reconnect | idle | crash | rollback | late | fsauto
# late 场景不套 controls-session（先起 Native 再起私有 PipeWire/MPRIS/托盘）

# 私有双输出（KWin 虚拟输出）
env ... scripts/isolated-session.sh /usr/bin/python3 ../lab-m7/multioutput.py <fresh-outdir>

# 托管/旧版 Quick 回归（同包复核）
env ... AFLOAT_NATIVE=$(realpath ../neon-build/build/afloat-native) \
  scripts/isolated-session.sh scripts/isolated-niri-run.sh --command \
  /usr/bin/python3 ../lab-handoff/lab.py managed <fresh-outdir>
env ... AFLOAT_NATIVE=$(realpath ../artifacts/launcher-1a72bba6/afloat-native) \
  scripts/isolated-session.sh scripts/isolated-niri-run.sh --command \
  /usr/bin/python3 ../lab-handoff/lab.py compat <fresh-outdir>
```

## 验收结果

- **C 候选会话入口与单客户端一致性（`runs/candidate6`，17/17）**：
  - 进程与图层：进程树只有 `afloat-native --shell`，无 `qs`/Qt；Niri `layers` 列出 `afloat-native-bar` 与 `afloat-native-wallpaper`。
  - 总线与路由：`afloat-native-ipc native status` 返回 `desktop`，能力串含新增 `settings.toggle`、`native.preferences`；`org.freedesktop.Notifications` 的 owner PID 即候选原生进程。
  - 入口：生成的 `afloat-hotkeys.kdl` 通过 `niri validate`；从文件解析的 spawn 命令在剥离 `AFLOAT_*` 环境后仍能打开/关闭启动器（`event=focus entered=1 editable=1`、`event=unmapped`）并打开原生设置（`event=preferences_open`）；第二个候选入口被单宿主锁拒绝（rc=1 `already active`）。
  - 设置直写热载：搜索 `height`、`Down`、`Right`，`settings.json` 的 `bar.height` 48→49，trace 为 `config_write domain=settings ok=1 created=0 backup=1 row=7 via=standalone` → `standalone_reload moved=1 ... prefs_rev=4` → `bar_configure ... height=49`；未知顶层 key/大整数/顶层顺序保留，`backups/settings.json.v0001.bak` 与写前字节一致。搜索 `dnd` 回车切换勿扰，`config_write ... row=13 via=standalone` → `standalone_reload visual=1`。关闭设置后 `--inspect-config` 报 height=49（05 实拍顶栏变高）。
  - 布局直写热载：右键时钟出现独立菜单（向左移动/向右移动/移至下一分区/壳层设置），点击「向左移动」→ `config_write domain=layout ok=1 created=0 backup=1 action=move-left via=standalone` → `standalone_reload sections=1`；`layout.json` 中 `clock:0 order=4`、`settings:0 order=5`，未知字段与禁用 `divider:0` 保留，`backups/layout.json.v0001.bak` 与写前一致；齿轮移到时钟右侧（06/06b 实拍）。
  - 独立全屏：启动 kitty 并 `niri msg action fullscreen-window`，trace `fullscreen_state output=winit fullscreen=1 enabled=1` → `bar_reveal ... reason=host enabled=1 fullscreen=1 revealed=0`，顶栏收起（07 实拍），`debugFullscreenBar state` 返回 `{"enabled":true,"outputs":{"winit":{"fullscreen":true,"pinned":false}}}`；退出全屏 `fullscreen=0`、顶栏恢复（08 实拍）。
  - SIGTERM：候选监督进程记录 `candidate_exit code=0 signal=0`，原生 trace `event=exit`。
- **F 自动隐藏热改（`runs/fsauto3`，2/2）**：设置页「顶部栏」页按 5 次 `Down` 选中「全屏时自动隐藏」并回车关闭，`config_write domain=settings ok=1 created=0 backup=1 row=12 via=standalone` → `standalone_reload prefs_rev=4`；再全屏窗口，trace `fullscreen_state output=winit fullscreen=1 enabled=0`、`bar_reveal ... reason=host enabled=0 fullscreen=1 revealed=1`，顶栏仍覆盖在全屏终端上方（02/04 实拍），`debugFullscreenBar state` 为 `enabled:false, fullscreen:true`。
- **C5 异常退出与重启（`runs/crash2`，5/5）**：SIGKILL 后监督进程记录 `candidate_exit code=137 signal=9` 并退出；`layers=[]`、通知总线无 owner；孤儿 socket 仍在但 IPC 回执 rc=69 `unavailable: Connection refused`；`settings.json`/`layout.json`/`launcher.json` 字节不变；再次启动回收 socket 恢复图层与 `status=desktop`（02 实拍）；正常退出清理图层。
- **S 1.25× 缩放（`runs/scale2`，2/2）**：`bar_configure output=winit width=1024 height=48 scale=1.250`，启动器正常打开（00/01 实拍）。
- **N Niri 流断连重连（`runs/reconnect2`，1/1）**：经私有 Niri socket 代理强制断开 1 条连接，trace `niri_disconnected retry_ms=2000` → 约 2 秒后第二次 `niri_connected` → `bar_state connected=1`，启动器仍可打开（00/01 实拍）。
- **L 依赖晚到（`runs/late5`，4/4；不套 controls-session）**：启动 Native 后再起私有 PipeWire/WirePlumber/pulse/null sink、MPRIS 与 SNI 托盘项；晚到前媒体 players=[]、音量 IPC rc=76；晚到后无重启即 `spectrum_source mode=pipewire`/`spectrum_reconnect`、`media_state players=1`、`tray_state items=1`，`VolumeService stepVolumeUp` 成功 62→67%（01 实拍出现媒体胶囊）。
- **I 闲置/DPMS/STOP-CONT（`runs/idle2`，1/1；闲置 120 s）**：`power-off-monitors`/`power-on-monitors` 与 SIGSTOP/SIGCONT 后，IPC `status=desktop`，启动器可打开（00/01 实拍）。
- **R1 发布与回退（`runs/rollback2`，10/10）**：
  - `install` 旧版 `1a72bba6-6cf31aa4` 原子落盘并置 `current`；篡改 bundle 被拒绝（`checksum mismatch: afloat-native`，staging 为空、`current` 不变）；再装候选 `9b24517f-919213a3` 时 `previous=旧版`。
  - `rollback-native` 后 `current=1a72bba6-6cf31aa4`、`previous=候选`，旧版 `--inspect-config` 可读当前配置（height=52），三份配置字节在回退前后完全一致；用户新增 `userAdded.field`/`userLayout`、未知 key 与两份 release 均保留。
  - 构造不可读配置（未知 widget）+ future bundle：`install` 返回 rc=1 `installed ffffffff-919213a3 but refused to activate: configuration unreadable (bar: 1 unsupported enabled widget(s)); keeping current=1a72bba6-6cf31aa4, mode=native`，指针/模式/配置字节不动；`rollback-native` 目标不可读时同样拒绝且不换指针。
  - `rollback-quick` 仅写 `mode=quick`，两版 release 与指针保留；候选入口在 `mode=quick` 下 `exec scripts/afloat-session --quick`（`event=candidate_fallback mode=quick target=quick`，进程树出现 `qs`、未启动 `afloat-native`），Quick 启动后用户新增数据与 release 目录仍在。
- **M 多输出热插拔（`runs/multi6`，4/4；私有 KWin 双虚拟输出）**：两输出各建一顶栏；`kscreen-doctor output.Virtual-0.scale.1.25` 仅使 Virtual-0 出现 `bar_scale ... scale=1.250` 与 `bar_configure width=819 scale=1.250`；禁用一个输出后 `bar_output_removed ... reason=hotplug remaining=1` 并移除壁纸层，重新启用后重建（`bar_output_added output=Virtual-0 total=2`、新 `bar_frame_callback`）；native 保持 `desktop`。
- **同包回归**：托管 Quick 宿主 `runs/managed-m7` **17/17**（`check-shell --all` 退出码 0、宿主 reject 0，上一包 settings/layout 租约行为不变）；旧版 `1a72bba6` `runs/compat-m7` **6/6**（仍走旧 `adjust:` 路径、无 v2 租约授予、启动保留原始 widgets 模型；gate 退出码 0、reject 0）。
- **门禁**：`meson compile -C ../neon-build/build -j 2` 退出码 0；`bash scripts/check-theme-tokens.sh` 退出码 0；`python3 scripts/native-inventory.py | cmp - .specs/native-migration-inventory.md` 退出码 0；`git diff --check` 退出码 0。纯原生候选各场景日志 `ERROR`/`failed`/`reject` 均为 0（等价门禁）。

![M7 独立桌面候选：无 Quick 桌面、设置直写、布局移动、全屏、缩放、依赖晚到、回退、崩溃恢复与唤醒](candidate-session.png)

上起：候选原生桌面（无 qs/Qt）→ 原生设置页 6 页；搜索 height 48 → 顶栏高度 49 热载；右键菜单 → 向左移动后齿轮到时钟右侧；全屏收起 → 1.25× 缩放；依赖晚到后媒体出现 → 整套回 Quick 回退；SIGKILL 后重启恢复 → 闲置唤醒后启动器可用。完整检查行与 trace 见 [`candidate-session.txt`](candidate-session.txt)。

## 已知边界

- 独立设置页当前为 6 页 29 行直写白名单（外观 7、顶部栏 6、通知 6、操控 2、电源 2、组件 8）；文本行、颜色方案联动、语言、壁纸选择等仍未投影，独立模式也不再输出旧 `adjust:`/`edit:` 文本行。独立右键菜单提供 `move-left`/`move-right`/`move-section` 与 `shell-settings`，不提供 Quick 专用的 `remove`/`layout-mode`。
- `R1-06` 中不兼容配置下 future bundle 目录本身已原子安装进 `releases/`，但拒绝激活且不改 `current`/`mode`/配置（半更新对读取方不可见，目录保留供排查，不自动删除）。
- `R1-09`/`R1-10` 验证了 Quick 回退入口的执行替换与配置/发行目录保留；隔离会话中 Quick 停留在启动锁黑屏阶段，未取得完整 Quick 桌面截图。
- 所有验证均在隔离虚拟输出与假桩服务下完成：真实物理多屏热插拔、真实 GPU/实屏、真实 PAM 锁屏与登录入口未在本包放行或验证。
