# Afloat Native · 顶栏与启动器

## 托管模式推进记录（M3–M5）

以下工作包均在隔离 Niri / 隔离 KWin 会话实拍验收并通过 `scripts/check-shell.sh --all` 与旧版 `1a72bba6` 兼容回归，未修改日用启动入口：

- [全屏自动隐藏与边缘唤回](fullscreen.md)（`bar-fullscreen:1`、Overlay 层、离散输入区、3px 提示条）
- [多输出顶栏生命周期与热插拔](multioutput.md)（`multi-output` 能力握手、双输出独立缩放/主屏切换/热插拔清理）
- [设备弹层与顶栏右键上下文菜单](devices.md)（`bar-devices:1`、亮度/电量/网络/蓝牙弹层与分组右键菜单）
- [长按 Super 窗口提示弹层](hint.md)（`bar-hint:1`、卡片点击聚焦、全屏态自动固定与收起）
- [顶栏视觉与配置热同步、溢出标记与托盘子菜单桥](parity.md)（共享屏幕圆角遮罩、组件配置热改、`…` 溢出标记、4px 走廊桥与 `InOutQuad` 退场）
- [托管通知中心与 ToastStack 交接](notices.md)（`bar-notices:1`、单显示者 Toast 与通知中心交互回写、Quick 无缝回退）
- [时钟、日历日程、世界时钟与天气弹层](calendar.md)（`bar-calendar:1`、逐秒本地/世界时钟、事件圆点、选日筛选与完成态回写）
- [托管媒体弹层与歌词行](media.md)（`bar-media:1`、跨播放器合并、本地封面缓存兜底、顶栏双行歌词与弹层 1–2 行歌词条）
- [原生频谱、节拍与媒体视觉](spectrum-beat.md)（24 频带镜像频谱带、节拍波前与柱外光晕、顶栏进度条脉冲、弹层 40px 频谱带；私有 PipeWire 实采与 `AFLOAT_SPECTRUM_FILE` 回放）
- [原生音乐覆盖层](music-overlay.md)（顶栏媒体胶囊切换 340×130 悬浮卡片：封面块/标题/艺术家/控制行/金色进度条、工具态与本地 shuffle、键盘焦点/Esc、点击闪光、playlist 交完整媒体弹层；与 Quick `OsuMusicOverlay.qml` 同区域对照）
- [独立模式媒体歌词](lyrics.md)（`native/lyrics` 随 `media` 组件启停桥接子进程，对齐 Quick 歌词会话规则；`Controls::mediaView()` 统一托管快照、本地 MPRIS + 歌词与仅网页会话，顶栏双行、弹层两行歌词条、覆盖层共用）
- [系统托盘收起抽屉的图标菜单](tray-drawer-menu.md)（抽屉行拆出独立菜单按钮并支持右键，普通 `ItemIsMenu=false` 图标可进入其 DBusMenu 与嵌套子菜单，左键仍激活主操作）
- [壁纸背景层、双槽解码与圆形揭示](../wallpaper/README.md)（`wallpaper:1` 接管首帧、五种填充模式、启动/实时圆形揭示、清空淡出与失败回退）
- [配置合并写入器与版本备份](config-store.md)（`native/config_store` 与 `--config-set`：未知 key/顺序/重复实例/大整数保真、版本化原字节备份、`flock` 单写者、原子替换与失败回退；隔离私有桶保真演练与写入→重启回读→回滚实拍）
- [配置单写者租约与启动器 rail 写回](config-lease.md)（`config-lease:1` 双向握手：托管租约授予/Quick 暂停写 `launcher.json`/停止释放；独立与托管均以 `ConfigStore` 合并写回 `railExpanded` 保留未知 key 与版本备份，旧版 `1a72bba6` 不请求租约继续走 Quick 旧路径）
- [settings.json / layout.json 写入交接与监听暂停/恢复](config-handoff.md)（`config-lease:2` 分域状态机：Native 设置中心首批白名单行与顶栏移动动作经租约合并写回，Quick 停监听/停写/flush 后授予、释放后抑制写回并显式 reload；含超时放弃与旧版兼容实拍）
- [独立模式 IPC v2 与原生控制面](ipc-standalone.md)（`v2` 带参帧/回执、媒体/音量/亮度/全屏诊断 21 条路由、托管模式下旧式裸 datagram 封堵；私有 PipeWire、MPRIS 桩与 `brightnessctl` 假桩实拍，旧版 `1a72bba6` 客户端/服务器双向兼容）
- [独立模式设备后端](../standalone-devices/README.md)（M4 独立 `--shell`：亮度、UPower/logind、NetworkManager、BlueZ 只读采样与动作回读；托管模式保持 `bar-devices:1`）
- [顶栏与 Quick 风格对齐（对比检查与修复）](bar-fidelity.md)（同配置隔离实拍 Quick / Native 改前改后：忽略未随附的 `system-monitor`、ActiveWindow 12 Bold + 内容宽 + `desktopLabel`、工作区指示条、4px divider 槽 + 按实例 opacity、托盘 pinnedIds 语义、42px 槽与 24px 图标、亮度竖条、电池电量条与双行读数、网络速率双行、时钟格式/对齐、媒体尺寸、hover 面色；未覆盖悬停弹层/落字动画/通知摘要双行等）
- [顶栏时钟与 Quick 对齐（滚动数字、秒表盘与 mono 字体）](clock-fidelity.md)（4/6 格裁切滚动数字带 OutCubic 2400/1200/300ms、顺时针秒表盘、`appearance.fontFixed`/`fontFixedScale` 解析、Quick 两行 line-box 几何与 Qt 格式化 token 补齐；隔离对照与连拍实拍 + candidate 17/17、managed 18/18 回归）
- [独立桌面候选：会话入口、配置直写、全屏与发布回退](candidate-session.md)（M7 隔离候选：`scripts/afloat-native-session` 单宿主会话入口与热键生成、`native/deploy.py` 不可变发布/`rollback-native`/`rollback-quick`；独立设置页 29 行直写、右键布局直写、独立全屏判定与 `autoHideFullscreen` 热改、1.25×/Niri 重连/依赖晚到/崩溃重启/闲置唤醒/双输出实拍；仍不接管真实登录与锁屏）
- [原生锁屏核心：单锁拥有者、PAM 隔离与恢复边界](lock-screen.md)（M8 隔离验证：`ext-session-lock-v1` 每输出锁面、独立 `afloat-native-pam` helper（`pam_permit`/`pam_deny` 夹具）、`lock.lock`/`lock.unlock`/`lock.isLocked` 路由、启动锁一次性标记与重载跳过、锁态桌面入口封锁；认证失败/成功、helper 缺失、首帧提交后拒绝释放、SIGKILL 保持锁定、回退旧版 `1a72bba6` 不解除锁、新版本重新接管后仍需 PAM、1.25× 实拍；真实 PAM 与实机锁屏待专门检查）
- [锁屏动作栏与独立启动器会话命令](session-actions.md)（M8b 隔离验证：锁屏右下挂起/关机/注销三按钮（两步确认、Esc、状态行、指针与 Tab/Enter/Space）、失败与单在途禁用、无 `XDG_SESSION_ID` 注销禁用的假桩实拍；独立启动器注入锁定/睡眠/重启/关机/注销五行命令，`cmd-lock` 直接锁、`cmd-suspend` 直接执行、其余走原生确认幕布并可失败重试；真实 `systemctl`/`loginctl` 动作留待实机检查）

## 托管模式 · 1a72bba6

**可热改顶栏，未达到默认桌面替换条件。** 在配套宿主的单屏托管模式下，Quick 合并高度、边缘、浮动边距和三区启用组件，Native 更新现有 Layer Shell 表面和已展开面板的避让范围。服务按布局增删；[蓝牙](bluetooth.md)仍由宿主控制。旧子程序不订阅，未知组件使托管子程序退出，Quick 接管。

[会话记录](live-layout.txt) · 私有 KWin/Xwayland/Niri，1280×800，1×。从原生设置将栏高 48 → 49，顶部改到底部，再开启浮动（间距 4，宽度 1272）。随后在私有配置桶更改 layout.json 的 layoutModel，观察组件移动、托盘增删、蓝牙退订和重订。右下是最后加入未知 ID 后的 Quick 回退，不是 Native。宿主的布局编辑模式仍由 Quick 接管。

![顶栏与已打开设置面板同步变化](live-layout.png)

两个时钟过去共用相同动作标识，导致悬停左侧时日历出现在右侧。现按同类组件的出现次序区分命中、悬停和弹窗；同一轮指针从左移到右，日志锚点分别为 59 和 1148。上排修复前，下排修复后，均为原始桌面底部裁剪。

![两个日历的锚点](anchors.png)

局限：不承诺每个重复实例的独立偏好和所有动效均等价；全屏边缘唤回、多输出生命周期、设备页面和真实热插拔尚未通过接管验收。此处更新不适用于独立 --shell。

## 初期原生顶栏基线

**可以继续迁移，不应接管日常桌面。** 两个界面已共用一个 Noctalia UI 进程、渲染上下文、应用索引、图标缓存、样式和动效原语。没有把 Quickshell 嵌入原生窗口。客户端版本 `973c8ac9`（画面来自启动调度调整前的 `ee1335e0`）；构建、依赖、授权说明见[上级说明](../README.md)。不改宿主快捷键和会话服务。

## 同场景画面

同一私有 Niri、同一对 kitty 窗口和布局顺序，1280×800，1×，条高 48，固定暗色、透明度 0.7、无模糊。以下为 grim 直接截取的顶部 64 像素，分时拍摄。Quick 加载原版 `Bar.TopBar`，不注入壁纸色；私有会话无音频与 UPower 服务，状态不可当成数据对照。

Quick

![原版顶栏](quickdark.png)

Native

![原生顶栏](nativedark.png)

左侧窗口身份、两端竖线、中心数字牌和窗口焦点条已对齐。字重、留白、时钟仍不同。原生右侧是读数，不是原版的完整控件：没有通知、音量等按钮，也没有对应弹层。参看[集成启动器](shell.png)与[底部浮动亮色布局](bottom.png)。

## 入口和边界

- 在**独立会话**运行 `afloat-native --shell`。无参数只运行启动器。两者复用一个私有运行目录下的 socket，不能在同一目录同时启动。支持 `open`、`toggle`、`close`、`quit` 和 `launcher toggle`。原来的 `scripts/afloat-ipc` 仍只控制 Quick。
- 从注册配置的入口路径计算 Quickshell 状态目录，或指定 `AFLOAT_STATE_DIR`。启动时只读 `layout.json` 和 `settings.json` 的已支持字段，不执行自定义 QML。支持左右中区、顺序、启用、上下位置、高度、浮动边距、面板透明度、明暗及按时间切换、时钟秒位。未识别控件记录并跳过。无布局时提供原生默认排列；原布局不含启动按钮时仍可用快捷键。
- Niri 仅连接显式绝对路径 `NIRI_SOCKET`。断开清空窗口，约 2 秒重试，不重放操作。窗口按列和行排列；工作区的活动窗口与输入焦点分开，独占启动器不会把标题改成桌面。状态线程每 2 秒采样 /proc 和 sysfs：CPU、内存、首个电池、背光和物理链路；链路不等于互联网连通性。
- 在私有 Xvfb/Niri、私有 D-Bus 观察双窗口重排、点击图标、点工作区和滚轮切换、经代理断线重连、点击启动器、Super+Space、输入、Esc、IPC、焦点恢复及退出清理。顶栏不取键盘；启动器关闭先交还输入再退场。底栏 52 + 边距 8 时启动器获配 1280×740。无产品 QML 修改。
- 尚非完整替代：单栏单输出；未复刻多屏、拖拽配置与热加载、全屏边缘唤回、壁纸取色、合成器模糊、所有动效和时钟格式。系统配色自动模式退回时间表。未接管托盘、音频、媒体、蓝牙、通知、设置、壁纸、会话与锁屏。应用以外的启动器模式仍未接通。既有插件继续走日常 Quick。

## 可复测方法

从实验 worktree 运行，使用[上级说明](../README.md)的依赖和独立构建结果。现有部署把新二进制单独保存在父目录 `afloat-native-shell`，不覆盖独立启动器。下列命令每次指定不同的空结果路径。私有 Niri 的 socket 只传给原生集成进程，绝不继承宿主 Niri。基准只测应用模式。

```fish
env AFLOAT_NATIVE=(realpath ../afloat-native-shell) AFLOAT_MATCHED=1 AFLOAT_NATIVE_SHELL=1 AFLOAT_PREWARM=1 scripts/isolated-session.sh scripts/isolated-niri-run.sh --command /usr/bin/python3 scripts/native-lab/sample.py native ../sample-warm 5 3
env AFLOAT_NATIVE=(realpath ../afloat-native-shell) AFLOAT_MATCHED=1 AFLOAT_NATIVE_SHELL=1 AFLOAT_PREWARM=0 scripts/isolated-session.sh scripts/isolated-niri-run.sh --command /usr/bin/python3 scripts/native-lab/sample.py native ../sample-cold 5 3
env AFLOAT_MATCHED=1 scripts/isolated-session.sh scripts/isolated-niri-run.sh --command /usr/bin/python3 scripts/native-lab/sample.py qml ../sample-quick 5 3
python3 scripts/native-lab/report.py ../sample-warm ../sample-cold ../sample-quick
```

把等待值 5 换成 0 可测刚就绪的请求；加 `AFLOAT_LAB_SCALE=1.25` 可测分数缩放。若宿主可访问 GPU，运行 `scripts/native-lab/compare.py --shell`，对照禁预绘用 `scripts/native-lab/compare.py --shell --no-prewarm`；不加 `--shell` 保留独立基线。硬件命令不接受 llvmpipe。此轮环境无 /dev/dri，不能套用[上一版 Radeon 成绩](../radeon.md)。

## 读数注意事项

- 进程报告 ready 不代表首帧已经提交。初始 100 ms 合并 Niri、应用与硬件状态；若此时已收到打开命令，先让启动器完成展开再建栏。已启动的绘制不能被 IPC 抢占。正常空闲路径在顶栏首个 frame callback 后用无角色、无输入区的 EGL 表面预绘。它仍消耗主线程时间，不是免费提速。
- 首反馈以非零波浪进入画面后的交换为准，焦点仅是可输入的代理，不能当成字已显现。表中时间含 IPC 客户端。Quick 为 JS 收到 frameSwapped 的时刻，Native 是 EGL 交换返回，而非物理上屏。Quick 首屏取标题相交且首批就绪；Native 数进入视口的行中心，1280×800 下均为 9 行。最大间隔只算展开期相邻交换，不含首帧等待。PSS 为关闭后约 3 秒值，不是长期驻留或换页表现。
- `frame_cost` 记录每次打开前 8 帧。prepare_us 包含 chrome/editor/list/icons，不可重复求和。draw_us 还含上下文、字体、驱动等主线程开销；present_us 含交换和收尾，不是 GPU 时间。预绘要覆盖中文字体的实际字号与字重，且匹配输出比例；只预绘标题不够。1.25× 下可绑定 7 行但第 7 行中心永远在裁切区外，日志分别写 rows=6 和 bound=7，避免误报未完成。

## 软件渲染结果 · 2026-12-14

私有 Niri 26.04 → Xvfb，Mesa 26.3.1 llvmpipe，1280×800，1×，48 px 顶留。Native 为带真实顶栏的进程，Quick 为独立启动器（非全 Shell）。同一份 120 条应用目录，Quick 私有副本禁用内置命令。新 HOME 和 XDG 缓存，不清页缓存。主表均在就绪 5 秒后首次打开，关闭后复开；Native 顺序为禁用、开启、开启、禁用预绘，随后两次 Quick。主表只取本轮末段的数据：中途观察到电源状态和客户端启动耗时显著变化，不与前段绝对时间混算。Quick 报告构建 Qt 6.12.0、运行 Qt 6.12.1，两个样本都完成，但不能排除版本影响。样本很少，不作统计外推。

每格为两次实测值，单位 ms，四舍五入。前三个时间列从发起命令计，**不是** report.py 的 IPC 后耗时，需加 send→ipc。

|动作|实现|首反馈|获得焦点|九行首屏|最大交换间隔|
|---|---|---:|---:|---:|---:|
|首开|Native 禁预绘|94 / 87|99 / 91|559 / 549|92 / 68|
|首开|Native 预绘|24 / 24|28 / 28|535 / 548|65 / 68|
|复开|Native 预绘|19 / 21|23 / 25|537 / 544|22 / 21|
|首开|Quick|350 / 343|362 / 355|587 / 575|31 / 31|
|复开|Quick|59 / 56|52 / 51|477 / 478|19 / 19|

- Native 预绘本身花 138 / 128 ms。与禁预绘相比，首反馈明显提前，但九行首屏的改善小得多；与 Quick 相比复开首反馈早，九行首屏反而晚约 60–67 ms。首开最大交换间隔仍超过 Quick 两倍。下一项优先处理可见内容开始绘制时的长帧，而非缩短动画。
- 关闭后进程树 PSS：Native 预绘 104.8 / 105.0 MiB、禁预绘 103.3 / 103.6 MiB，Quick 640.4 / 632.3 MiB。只描述该软件渲染环境，不代表宿主 GPU 或完整桌面的差值。
- 另外单测刚就绪即打开：Native 无预绘，发到收 16 ms、首反馈 319 ms、九行 658 ms、最大间隔 256 ms，日志先 settled 后 bar_configure。125% 缩放一轮在预绘后首反馈 23 ms，六个可见行中心约 385 ms；不与九行横比。无参数独立启动器也完成首开、关闭、复开和退出。
- [采样记录](samples.zip)收录事件和客户端日志，应用目录只留 SHA-256。解包后在本仓库用 `python3 scripts/native-lab/report.py /path/to/warm1 /path/to/cold1 /path/to/quick-bar1` 读取。附带 `dark.log`、`bottom.log` 为交互画面同期记录，`custom.log` 为断线重连与输入记录（较早版本）。
