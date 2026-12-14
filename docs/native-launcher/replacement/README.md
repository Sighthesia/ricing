# 可逆替换 · 2026-12-14

**单屏启动器可以替换；顶栏可选；不能卸载 Quickshell。** 独立分支 `experiment/native-launcher`，原始基线 `166f2555`，本轮自 `1f72479c`，候选代码 `60149e60`、采样器 `c447b459`。C++23 + [Noctalia 5.7.0 lib](https://github.com/noctalia-dev/noctalia/tree/e0a4374110154eda3c0d012f70a4e375f0f33a27/lib)，不链接 Qt；**混合桌面本身仍有 Qt**。没有改宿主启动项、绑定、换页策略、锁屏或 PAM。

## 用户看到什么

同一隔离 Niri、1280×800、1×、暗色默认布局的实拍。上方是 Native，下面是强制结束子进程后由原入口重新打开的 Quick。均截取顶部 465px，非效果图。

![Native 接管](candidate.png)
![Quick 接力](returned.png)

可见差别集中在文字基线、搜索光标、部分图标回退、托盘收纳和侧栏入口。Native 用 GIO，120 个应用；Quick 127 条，还含 5 个内置命令和不同的条目过滤。关闭两边的专有条目后才作等目录计时。两套渲染器不是像素等价，接近的静帧也不等于相同的动效。

- `Ctrl+1/2/3` 对应应用、剪贴板、快捷键，仍支持原来的 `launcher` / `island` IPC。应用从后台索引，按使用次数和上次启动排序。只启动了私有 `Zinnia Lab Fixture`（touch 临时文件），原版缓存记 1 次，重启后 [Native](sorted.png) 与 [Quick](classic.png) 排序一致。[折叠侧栏](reopened.png)重启保留。缓存只有 Quick 写。
- [剪贴板](clipboard.png) 用私有 cliphist，Enter 解码并复制，不模拟粘贴；Shift+Delete 删除。实测中文回读和 3→2 条。对二进制只展示摘要，不代替原版缩略图。[快捷键](shortcuts.png) 读 Niri 配置，Enter 复制组合键，不盲执行配置；回读 Super+Space。
- 托管时侧栏「完整启动器」、Ctrl+4 或 `scripts/afloat-ipc launcher classic` 保留原版命令、会话确认与高级功能。鼠标和键盘交接后，Niri 只有原版启动器持有 Exclusive。没有执行电源命令。
- [媒体](media.png) 使用私有 mpv、MPRIS、静音音轨和虚拟设备；暂停、定位至约 137 s、恢复均收到播放器回读。音量、设备与托盘的独立实测见[控件](../controls/README.md)。
- 仅独立 `--shell` 尝试取得空闲的通知总线名，不排队、不替换已有 owner。支持替换、关闭、超时、动作、悬停、置顶、未读、勿扰和清理。内存历史上限 120，图片保留预算 8 MiB；实现限额，不代表做过压力测试。私有通知动作收到 `show`，替换复用原 ID，勿扰下历史增长但弹窗为零，1200 ms 后超时消失。托管模式不争抢通知服务，铃铛、勿扰和设置交回 Quick。

|独立：同时到达两条通知|替换后打开中心|
|---|---|
|![弹窗](popup.png)|![通知中心](history.png)|

## 入口与回退

**注册目录原地部署补充**：若保留原来的 `qs -c afloat` 登录命令，独立部署分支 `deploy/native-launcher`（`581e9649`，基于 `166f2555`，不与完整实验分支叠加）支持在注册目录的 `Afloat/Native/` 下安装二进制 `afloat-native`，文本文件 `mode` 写 `launcher` 启用，写 `quick` 停用。未安装默认走 Quick。仅在该部署分支使用这个选择器。保留原有插件、注册名与快捷键。

托管版应使用 `78ce59cc` 或后续构建（本次部署 SHA-256 `6b629fde2d0882bce8ba516c8392daf934021ff6213a474280b4fa5882c8f8d8`）。此前接收器把未收完整的长排序消息按短命令限长处理，导致挂载后正常退出；空配置不会触发。私有会话填入 256 条模拟历史后复现，修正为跨读拼接、超长丢弃单行后，同一配置首开、停用、重启及日志门禁通过。以下性能与初始产物摘要仍对应原采样版。

仅用于下次会话的**唯一**入口，不能在日常桌面上叠加运行。沿用已有 `~/.config/quickshell/afloat` 注册和配置键。脚本先核对注册的 shell.qml 是否就是该 checkout，再拒绝已有的具名实例；不做安装、不改软链接。旧版源码直接启动 `qs -c afloat` 仍是默认行为。

|新会话入口|职责|
|---|---|
|`scripts/afloat-session --quick`|原版，完全不启动 Native|
|`scripts/afloat-session --launcher`|保留 Quick 顶栏；只有三种启动器模式交给 Native，兼容性优先|
|`scripts/afloat-session --desktop`|另接管顶栏及其原生控件；Quick 仍负责壁纸、设置、通知、锁屏、会话服务等|
|`$AFLOAT_NATIVE --shell`|独立服务与界面对照，不是登录会话替代品|

构建和许可见[主说明](../README.md)。托管脚本优先读 AFLOAT_NATIVE，默认取工作树同级的 `afloat-native-desktop`；没有可执行文件则走原版。需保留资源、脚本、普通 Quick 依赖和原版插件（可用 `scripts/build-beat-plugin.sh` 构建）。剪贴板依赖 cliphist、wl-copy 和现有历史采集；不另开采集守护进程。构建产物 SHA-256：`1fedbe4900064a7113208aabffe0d1568a198c31f4366eb84be45c27a7b55c6b`。

- 会话内 `scripts/afloat-ipc native status` 看状态，`scripts/afloat-ipc native stop` 恢复原版，`scripts/afloat-ipc native start` 重试。下次以 --quick 或原命令登录即可彻底回退。
- 单屏且宿主桌面就绪才启用。子进程收到宿主确认才映射，管道 EOF 退出。强制 KILL 后约 0.5 s 的抽样已恢复 Quick；STOP 挂起后，四个 2.5 s 心跳周期触发回退。失败不循环重启。实际复验了退出、重启、异常接管、旧入口重开、设置与通知切换。未测真机热插拔、实锁与解锁，不把保护分支当作实测。
- 顶栏不支持全部自定义组件、自动隐藏和配置热改；改设置后可 stop/start 重读。应用目录增删也可能需重启子进程。依赖这些能力时保留 Quick 顶栏或完整启动器。独立版没有宿主通知归档、完整设置、会话和锁屏，不要拿它替换整个 shell。

## 先看整套会话

接电，私有 D-Bus + Niri/Xvfb + 独立 PipeWire、虚拟设备和托盘夹具，默认暗色布局。每轮新 HOME、同一工作树本地 Beat 插件、普通动效，启动 6 s 后用同一 `scripts/afloat-ipc launcher toggle`，先开、关、再开、关。未发真实按键。脚本从调用前 250 ms 起，每约 5 ms 在外层 Xvfb 读两条 1080×4 横带，仅保留时刻与 CRC。表中取屏幕下方 y=735 横带的**首个变化 / 总变化次数**，上方 y=55 数据也在原始档。是合成输出实测，不是屏幕光子、应用帧率或九行就绪时间。采样不连续，单次轮询最大间隔 8.7–23.9 ms；波浪的位置和遮挡也会影响变化次数。

|按运行顺序|首开 ms / 次|复开 ms / 次|关后 PSS MiB|空闲 CPU %|
|---|---:|---:|---:|---:|
|Quick 1|122 / 28|90 / 29|820.3|13.2|
|Desktop 1|99 / 13|90 / 19|729.1|7.6|
|Launcher 1|124 / 10|107 / 15|827.0|13.1|
|Launcher 2|103 / 12|82 / 14|829.9|11.1|
|Desktop 2|76 / 15|88 / 19|820.0|7.2|
|Quick 2|111 / 25|85 / 34|857.3|10.6|

PSS 为关后约 7 s 的 qs 及其子孙进程，含 Native，不含独立的合成器、声音服务和采样器。5 s CPU 只计两端都存活的进程，单核 100%；此窗口主缺页增量和末端 SwapPss 均为 0。虚拟音频、cava 和不可达的系统总线使 CPU 不代表真机待机。六个完整会话均通过私有 `scripts/check-shell.sh --all`。私有 portal、Lid 抑制器、歌词桥等环境警告仍在；Qt 6.12.1 与 Quickshell 编译版本 6.12.0 有警告。首次隔离配置曾错用会话标记，普通启动锁在客体中出现，原版 OsuPasswordDot 有 MotionTokens 诊断；之后用私有 Niri socket 标记模拟重载，不将此作为锁屏验证。

停止备用启动器预热前，Launcher 方案两轮 PSS 为 938 / 897 MiB，Desktop 为 799 / 815 MiB；同阶段 Quick 也在 642–822 MiB 波动。优化后**没有证据支持仅换启动器会显著节省整套会话内存**。Desktop 首开较早，但复开接近，且 Native 横带变化较少；不能以进程占用或首反馈证明动画更顺。

## 拆开渲染与会话成本

以下为不同实验，不与上表相减。系统没有 /dev/dri，均为 Mesa 26.3.1 llvmpipe；[历史 Radeon](../radeon.md)不外推。全新私有 XDG，未清 OS 页缓存，未施加内存压力。相同 120 个系统条目，catalog SHA-256 `7b09db687b5b2e824731cb3e18d330357f1a95e86834d5470b21724c8909224e`，1280×800、1×、顶留 48、同一系统字体与动画时长。以下均从外部命令发起，含客户端。反馈/首屏为交换事件代理；首屏取 9 行文字，不等图标；两端可见性检查和时钟不完全相同。间隔为展开期间最大相邻交换间隔，不含第一次交换的等待。原始日志还记录 IPC、编辑焦点、第一行、图标、进程树、主缺页、PSI 和各自时钟。每条件 1–2 个样本，不估计分位数。

|样本|进程就绪 ms|首开：反馈 / 首屏 / 间隔 ms|复开：同口径 ms|关后 PSS MiB|
|---|---:|---:|---:|---:|
|独立 Quick，立即开|527|470 / 897 / 253|58 / 480 / 20|421.3|
|独立 Native，立即开|88|280 / 619 / 260|24 / 552 / 26|112.6|
|独立 Quick 1，等 5 s|541|473 / 771 / 34|58 / 481 / 20|571.7|
|Native 顶栏与服务 1，等 5 s|103|25 / 547 / 29|23 / 568 / 32|113.6|
|Native 顶栏与服务 2，等 5 s|88|27 / 563 / 30|57 / 598 / 33|115.4|
|独立 Quick 2，等 5 s|591|361 / 618 / 32|40 / 299 / 19|584.3|

后四行用 controls-session，Quick 是独立应用启动器，Native 是 `--shell` 含顶栏、服务和一次离屏预绘。就绪不含预绘时间，故单列进程冷开。Native 首开进步主要在预绘路径，冷开依旧有约 260 ms 长帧。热复开时 Quick 更早显示九行，且间隔更小。这里 Native 约 114 MiB **不是桌面会话内存**。

### 自然闲置 15 分钟

两边都只挂独立启动器，无顶栏和预绘。先开 Native，20 秒后开 Quick，进程就绪 5 秒后分别首开、复开，关闭后各等 900 秒。两段闲置重叠，唤醒错开约 21 秒。下表为同一次配对，**不是稳定加速比**。

|从外部请求起，ms|Native|Quick|
|---|---:|---:|
|首开反馈 / 九行|362 / 773|419 / 706|
|立即复开反馈 / 九行|25 / 558|47 / 319|
|闲置后：收到 IPC / 首反馈|76 / 125|83 / 175|
|闲置后：焦点 / 首行 / 九行|133 / 237 / 616|211 / 255 / 441|
|闲置后：最大交换间隔|25|28|
|请求前 PSS / SwapPss，MiB|0.7 / 73.6|27.9 / 417.8|
|请求前到约 2 s 后进程树主缺页增量|3,166|17,022|
|闲置 CPU，单核 %|0.000|0.477|
|唤醒前内存 PSI some avg10 %|1.74|0.23|

两端都有换页，启动时的缓存、唤醒时系统负载和内存压力不完全相同。主缺页可能来自文件映射；不能把每次缺页都归给 swap。Native 进程工作集较小，这次也较早响应并拿到焦点；九行仍落后约 175 ms。不能把独立进程换页收益套到混合会话。

## 验收证据和复现

[原始追踪、目录、私有服务回读和输入帧](evidence.tar.zst)。`final-*` 是完整会话，`tree-*` 为优化前，`matched-*`、`cold-*`、`idle-*` 对应上面的拆分实验。交互数据取自同一轮开发中的分步实测，非每次微调后所有服务重跑。最末候选复验了托管两模式、崩溃与挂起、原版接力、[52+8 底栏预留](bottom.png)、通知名不抢占（持有者 PID 956 保持不变）、空闲获名、剪贴板和独立退出。正常退出清除 socket 与图层，保留不持锁的 .lock 文件。

- `visual/` 私有 Niri 合成 Super+Space → IPC toggle，3 s 慢索引期间输入 term、Esc 清空并收起、快速重开，120 条结果到达，滚轮滚动、选到索引 24、分类、过滤及关闭。注入失败见 `failure/`。真实硬件快捷键与窗口提示争用未测。
- `pinyin/` 私有 Fcitx5 拼音，1.25×，候选定位、提交、预编辑中关闭再开。未验证宿主输入法配置、多屏或原工作应用焦点归还。
- 完整会话依赖原版环境、Afloat.Beat、OpenCV、python-xlib、psutil、Xvfb、Niri、私有 D-Bus、PipeWire、WirePlumber、pactl 及[控件夹具](../controls/README.md)。日志门禁仅在私有配置执行，不在当前桌面叠加运行。以下为 worktree 根的 fish 命令，每轮用新输出目录，AFLOAT_NATIVE 可改为重建后的绝对路径。

```fish
set -gx AFLOAT_NATIVE (realpath ../afloat-native-desktop)
set -gx AFLOAT_LAB_ICONS "$PWD/modules/lazerbar/icons"
env PYTHONPATH=(python3 -m site --user-site) AFLOAT_LAB_BIND=0 scripts/isolated-session.sh scripts/isolated-niri-run.sh --command scripts/native-lab/controls-session.sh scripts/native-lab/desktop-session.sh /usr/bin/python3 scripts/native-lab/resident.py desktop /tmp/afloat-desktop
env AFLOAT_MATCHED=1 AFLOAT_NATIVE_SHELL=1 AFLOAT_PREWARM=1 AFLOAT_WINDOW_HINT_TRIGGER_DISABLE=1 scripts/isolated-session.sh scripts/isolated-niri-run.sh --command scripts/native-lab/controls-session.sh env -u NIRI_SOCKET /usr/bin/python3 scripts/native-lab/sample.py native /tmp/afloat-integrated 5 3
env AFLOAT_MATCHED=1 AFLOAT_WINDOW_HINT_TRIGGER_DISABLE=1 scripts/isolated-session.sh scripts/isolated-niri-run.sh --command /usr/bin/python3 scripts/native-lab/sample.py native /tmp/afloat-idle 5 900
python3 scripts/native-lab/report.py /tmp/afloat-desktop /tmp/afloat-integrated /tmp/afloat-idle
```

完整会话的模式可换 quick 或 launcher。独立对照的 native 可换 qml，冷开将最后的 5 900 换为 0 3。回放已有档案只需解压并传入其中各计时子目录。不要向日常会话发实验 IPC。
