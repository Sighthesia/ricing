# Afloat Native → Neon 接手说明

**结论：可在既有架构上继续迁移，不需要重新起版。尚不可把日用会话整体切成 Native。** 这是一份交接索引；进度、依赖关系和最终验收以[全量迁移计划](native-migration.md)为准。不要把旧的实验报告或组件 ID 数量当成完成证明。

## 从哪里开始

- 仓库 [Sighthesia/ricing](https://github.com/Sighthesia/ricing/tree/feat/native-release)，分支 **feat/native-release**；交接前证据提交 `708975b9`，对应原生发行 `1a72bba6`。本机已有独立 worktree，在 Afloat 主仓根执行下列第一行。不要在主仓的 `perf/shell-first-open` 上直接改，也不要在 bt-demo、bt-host、layout-host 等夹具或派工树继续。有人并行开发时从该分支另开 worktree，另选构建目录。
- 先读本树 [AGENTS.md](../AGENTS.md)、[全量计划](native-migration.md)、[显示权与写入权](native-handoff.md)和[当前顶栏实拍](../docs/native-launcher/shell/README.md)。本树有同名旧索引的风险，CodeGraph 指向本树后先核对能否找到 Bar::reconfigure，找不到则按本树源码核实。
- 目标是原有 Quick 视觉与交互，不是重新设计。保留 Noctalia v5.7.0 的底层 UI、Wayland、渲染、文本与输入。遵循项目的视觉、动效和隔离验证 Skill。每组改动用英文 Conventional Commit，保留日志和实际帧，不自建自动化测试。

```fish
cd .agent-workflow/tasks/native-migration/source
git status -sb; and git log -3 --oneline
git merge-base --is-ancestor 708975b9 HEAD
```

## 当前能依赖什么

|部分|实现入口|验收边界|
|---|---|---|
|托管与回退|shell.qml、services/NativeBridge.qml、native/main.cpp、bridge.h、ipc_protocol.h|Quick 仍是桌面宿主；能力协商、分代回执、异常回退。日用上次回读为 launcher，不代表已安装本分支最新版。|
|启动器|native/panel.cpp、apps.cpp、sources.cpp、launcher_motion.h、editor_feedback.h、feedback.h|保留错峰、滑动选框、辉光、预编辑和虚拟列表。应用、剪贴板、快捷键已可用，完整对等尚未验收。[输入](../docs/native-launcher/parity/README.md) · [冷开口径](../docs/native-launcher/cold/README.md)|
|原生设置|native/preferences.cpp、services/NativePreferences.js|配套宿主中 Ctrl+, 或搜索 maxVisible；Esc 返回，Ctrl+4 交回 Quick。外观、顶栏、通知三分区。Quick 校验并写入，禁止第二写入者。[实拍](../docs/native-launcher/preferences/README.md)|
|托管顶栏|native/bar.cpp、bar_state.cpp、controls.cpp、niri.cpp|同一表面热改高度、边缘、浮动、三区、增删，重复时钟锚点已修复。14 种已发货 ID 均可识别，另有 system-monitor；不代表偏好、交互或多屏已等价。[热更新](native-bar-live.md)|
|设备和信息面板|native/audio.cpp、tray.cpp、media.cpp、notices.cpp、cards.cpp|托盘、混音器有私有服务回读。蓝牙徽标可用，设备与页面仍属 Quick；通知服务所有权随模式不同。不可把独立模式的 D-Bus 注册搬进托管路径。[蓝牙边界](native-bar-bluetooth.md)|

M0、AC-02 已验收；AC-03 至 AC-07 均有未结项。M4–M6 有部分实现；M7–M9 未放行。优先保住启动器长闲置后的响应，避免在首帧线程枚举字体、访问阻塞设备或同步跑进程。性能比较需相同显示、数据和预热条件，区分焦点、实际绘制、首行与完整标题，不拿历史启动器数字代表桌面。

## 第一包：M3 全屏自动隐藏和边缘唤回

1. 先把实际范围和验收条件写入本树 .specs。对照 modules/bar/FullscreenBarLogic.js、TopBar.qml 的 _sendReveal、services/FullscreenDetect.js、NiriService.qml 的 fullscreenOutputs。先看 Quick 同一场景的录帧和指针行为，再实现。仅凭焦点或窗口最大化不能断定全屏。
2. 推荐先做单输出托管闭环：复用宿主按输出判定的全屏状态，使用新增协商能力，不让旧版误收命令。Native 在 bar.cpp 管显示和输入，在 main.cpp 协调启动器、弹层和边缘；分离每个输出状态，便于下一包多屏。不要用全局布尔值替代输出身份。
3. 原版收起时保留同一个 layer surface 与独占区，只让绘制退场、输入收窄到边缘。指针已在边缘时不得反复唤回；离开再进入才重新触发。区分全屏与临时让渡显示权，不操作真实锁屏。热改高度、边缘和浮动后不得留下旧输入区。
4. **验收**：私有 Niri 中用真实窗口对照普通、最大化、真全屏、切工作区、退出全屏、禁用自动隐藏；覆盖上下栏、边缘停留与重入、弹层穿越、启动器开合、热改和回退。保留逐帧图、状态转移与日志；没有实测的项目单列。只在确认没有输入泄漏、双栏、反复开合或桌面重排后勾选对应子项，不直接关闭整个 AC-06/07。
5. 接着做多输出创建/销毁、缩放、热插拔和主屏切换，补齐设备弹层、窗口提示和上下文菜单，再按总计划推进。当前单屏限制是保护机制；先在隔离环境证明每输出一套条、独占区、焦点和销毁，再解除限制。不要为了展示多屏直接删掉 screens.length 守卫。

## 本机复现（从上述独立树根执行）

本机依赖在 ../../native-launcher/deps，原生包在 ../artifacts，项目外的 ../python 提供隔离 HOME 下可导入的 cv2/numpy。下面是 fish 单行命令。新机器参考[构建与发行](../docs/native-launcher/release.md)；Noctalia 固定为 e0a4374110154eda3c0d012f70a4e375f0f33a27。不要改上游检出。

```fish
sha256sum ../artifacts/launcher-1a72bba6.tar.zst
bash -c 'cd ../artifacts/launcher-1a72bba6 && sha256sum --quiet -c SHA256SUMS'
env CPATH=(realpath ../../native-launcher/deps/usr/include) PKG_CONFIG_PATH=(realpath ../../native-launcher/deps/usr/share/pkgconfig) JOBS=2 native/build.sh ../../native-launcher/deps/noctalia ../neon-build
python3 scripts/native-inventory.py | cmp - .specs/native-migration-inventory.md
```

归档 SHA-256：`4bb7424bd7106210386f908d5b3b7336f13b99d103a4e7beeb7a7eec774b3200`，解包目录 81 条摘要。更改源码清单后先暂存新文件再生成，脚本只统计已跟踪文件。

**只在以下整条隔离命令里启动桌面。** 下例打开 15 秒，读状态、检查日志并退出；不是宿主安装命令。改过代码后将 AFLOAT_NATIVE 指向自己的 ../neon-build/build/afloat-native。私有 Xvfb 可核对功能，不能作为 Radeon 性能对照。

```fish
env PYTHONPATH=(realpath ../python) AFLOAT_NATIVE=(realpath ../artifacts/launcher-1a72bba6/afloat-native) scripts/isolated-session.sh scripts/isolated-niri-run.sh --command scripts/native-lab/controls-session.sh scripts/native-lab/desktop-session.sh bash -c 'scripts/afloat-session --desktop & pid=$!; trap "kill $pid 2>/dev/null || :" EXIT; sleep 15; scripts/afloat-ipc native status; scripts/check-shell.sh --all'
```

预期状态 desktop，日志无项目 QML 或服务失败。采帧和输入必须在同一隔离环境内部完成。若改用私有 KWin/Xwayland，确保父窗口足够大；曾出现截图完整但指针被截在 y=479 的情况。额外真机验收与发布分开。

## 交付及切换边界

- 宿主仍用具名 `qs -c afloat` 和 scripts/afloat-ipc。launcher 只替换启动器，desktop 是托管接管顶栏，--shell 是独立实验，三者均不等于去掉 Quick。新二进制和配套宿主必须分清版本。
- 不复制真实配置、剪贴板或通知到夹具，不开启第二套日用 Shell，不执行锁屏自测、认证或电源动作。未知布局或失联保留 Quick 回退，不能同时写配置、注册同一服务或绘制两条栏。
- 未通过总计划的日用切换门槛前，不改默认启动、登录、锁屏或现有选择器。每包交代 commit、配套宿主、实测画面、回退结果、未验证项和下一步；不以“已编译”代替完成。
