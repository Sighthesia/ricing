# Afloat Native：发行与第一次交接

**范围**：从 74dc3d47 引入 experiment/native-launcher@f11d7fb2 的客户端、采样工具、历史记录和许可证，不替换 shell.qml、NativeBridge、主题、登录配置。独立进程提供启动器，不是完整会话。详见[迁移验收](../../.specs/native-migration.md)、[入口分配](../../.specs/native-handoff.md)。

## 构建两个可独立选择的程序

依赖见[开发构建](README.md#构建)，构建需 Git、tar 与 patch，发行另需 readelf。Noctalia 固定在 [e0a4374110154eda3c0d012f70a4e375f0f33a27](https://github.com/noctalia-dev/noctalia/tree/e0a4374110154eda3c0d012f70a4e375f0f33a27)，只编译 lib、解码器、图标解析器、键文件读取器及协议，不构建上游桌面。以下从干净检出执行，使用已有的 Noctalia 检出，最后一个参数是尚不存在的发行目录：

```fish
env JOBS=2 python3 native/release.py /tmp/noctalia-src /tmp/afloat-stage /tmp/afloat-r1
cd /tmp/afloat-r1; and sha256sum -c SHA256SUMS
```

应用图标由 [Noctalia IconResolver 和 FreedesktopKeyFile](https://github.com/noctalia-dev/noctalia/tree/e0a4374110154eda3c0d012f70a4e375f0f33a27/src/system) 在索引线程处理。构建脚本从固定提交提取这两对头文件与源文件到私有导出，不引入 GTK 界面和上游 Shell。许可证见 [NOTICE](NOTICE.txt)。[GIO 应用目录监视器](https://docs.gtk.org/gio/type_func.AppInfoMonitor.get.html) 在同一线程的私有主上下文中监听，变更后重新枚举，再整体提交给界面，避免逐项重排。

输入控件使用 [Noctalia Input](https://github.com/noctalia-dev/noctalia/tree/e0a4374110154eda3c0d012f70a4e375f0f33a27/lib/ui/controls) 的原生编辑、排版与输入法定位。[小补丁](../../native/noctalia-input.patch)只给主动启用的编辑器提供外绘光标、选区颜色和可见文字几何，不改变默认行为。构建时从固定提交导出 lib 至独立构建目录并零模糊匹配应用补丁，不修改上游检出。更新上游时核对 Input 的文字内缩、可见切片、光标与双向选区逻辑，再验证拼音预编辑、选择、删除和关闭重开。

[渲染补丁](../../native/noctalia-text.patch)同样只作用于私有导出。默认在图形初始化期间独立准备 [Noctalia CairoTextRenderer](https://github.com/noctalia-dev/noctalia/tree/e0a4374110154eda3c0d012f70a4e375f0f33a27/lib/render/text)，只移交一次，图形资源仍归主线程。仅有一颗可用逻辑 CPU 时保留主线程分片路径；`AFLOAT_PREWARM=0` 禁止启动时的后台排版和空闲预绘。见[实测](pressure/README.md)。

- 整目录搬移。每个程序的 NEEDED 文件列出 ELF 直接依赖，不把系统图形栈复制进包。可执行文件从 Linux 实际映像所在目录定位资源，不按 cwd 或正在跳转的版本链接查找。仅开发构建使用阶段内软链接。缺失启动必需文件会明确报错；完整校验使用 SHA256SUMS。
- 清单包含 Afloat 两套图标、Noctalia Tabler 字体与映射、声明、版本、快捷键辅助脚本。分类表由当前 LauncherCategories.js 静态生成并编入程序，仍属于构建输入；内置文字、着色器随程序/静态库。主字体回退由系统 Fontconfig 提供。GIO 应用目录、图标主题、Python 3、cliphist 等按相应功能使用。不是把 Quick 的翻译、完整插件或系统服务全部移进了发行包。
- 37444cb8 是 M0 基线。在另一干净检出、空 Meson 阶段重建，生成的二进制和 79 项清单与首次打包逐字节一致。83ef2c42 另含轻量客户端和配置投影；81 项清单通过校验。二者的图形程序均未链接 Qt，第二个程序只直接依赖 libc、libgcc_s 和 libstdc++。私有头文件目录可出现在第三方断言字符串里，不是运行时查找路径。
- 本机使用临时解包的 nlohmann-json、stb 头文件，未安装系统包。其他输出尺寸未在此批复验。历史样本记录的路径和启动方式对应旧实验版，不要裸拷贝新二进制复用旧版布局。

|版本|二进制 SHA-256|SHA256SUMS 自身 SHA-256|
|---|---|---|
|37444cb8|033084cebaa47b88a04a5fbc4bccaa5aa10736422832a82f41272a065e34df37|ce14afbcd9adc3ce4e21e5965fbbbca1936ff1d0eec1056bf52ae958b29346d3|
|83ef2c42|812a80b92339f65fc58a24d878d84abf2657b8516e91777351881505b5510f47|7acaeb9eeb9e505f882c4f8671515f096173628e45aac4e14a901a9440b266f0|

## 选择与回退

托管只从已注册、尚未启动的会话入口选择。显式设置 AFLOAT_NATIVE 为所需版本二进制的绝对路径，再由 scripts/afloat-session --launcher 启动；--quick 强制原实现，即便本地 mode 为 launcher。--desktop 仍为实验。不能在日常会话再跑一个宿主。旧版回退是选原发行目录或原兼容安装，不用新包覆盖旧包。原生托管时，常规调用仍由具名 Quick 仲裁，包含 classic 和会话内 stop/start。该路径没有修改宿主配置。

独立版的 AFLOAT_NATIVE 指向包内 afloat-native，显式 AFLOAT_IPC_BACKEND=native 才会使 scripts/afloat-ipc 选择同目录的 afloat-native-ipc。默认仍是 quick。原有无参、单命令、管道兼容协议保留。新客户端一次命令只发一次，回执是已分派，不是已经上屏或应用激活完成。

|操作|本批观测|
|---|---|
|native capabilities / status|v1 列出可调用入口和实际模式。独立版开放 launcher 的三个入口及 island 的五个入口；托管子进程不代父进程接管这些动作。|
|sh 调用与直接调用|在私有 HOME 中离开源码目录，真实打开应用页、关闭、打开快捷键页、关闭；两次可编辑、退场和释放焦点。|
|服务离线 / 不支持|无服务返回 69，未实现的 settings toggle 返回 76。参数错误返回 64，等待超时返回 75；不重发有副作用的动作。未知目标不记入普通日志。|
|配置|afloat-native --inspect-config 不需要 Wayland。只读 settings、layout、launcher；输出已知域、额外键数量、栏投影、折叠状态和不支持项数，不输出通用原始配置。旧式分区、重复时钟、旧占位 ID、未知字段与禁用项用隔离配置观察，前后散列不变。|
|交接拒绝|早期版本的损坏 settings 和当时未支持的蓝牙（现已支持[托管蓝牙与热布局](shell/README.md)）在检查时可见，托管桌面在 ready 前退出，原栏保持，Quick 仍可开关。没有承诺其他未实现的行为或实例偏好已完整对齐。|

以上为 83ef2c42 的起点。后续交接见下文；未把原生模式写入用户快捷键，配置的正式写入权仍属 Quick。

## 2026-12-14 观测

[私有采样、散列与动态依赖](m0-evidence.tar.gz)，从空目录解压后，在仓库根执行 `python3 scripts/native-lab/report.py /解压目录/m0-* /解压目录/m1-* /解压目录/gpu-*/data`。公用应用目录核对同为 120 项，不发布目录内容。每模式一次，机器当时持续换页，不能据此判定性能胜负或达标。

- 私有 Niri/Xvfb 完整会话，按外层下方色带变化计时，单位 ms；PSS 和 SwapPss 取关闭后 5 秒整树 MiB。默认本地选择器为 launcher，强制 Quick 仍能回退。旧版为 59606725 兼容程序；独立版数据不可与下表的整树直接比较。

|模式|首次 / 复开|PSS / SwapPss|日志门槛|
|---|---|---|---|
|Quick|1284.9 / 215.5|511.1 / 25.2|通过|
|旧托管|915.1 / 1316.3|498.9 / 0|通过|
|M0 托管|114.8 / 270.7|524.5 / 0|通过|
|M1 托管|729.1 / 400.9|527.0 / 0.1|通过|

- M1 曾在 6 秒采样点仍是 Quick，随后切换为 Native，剔除这轮混合样本，改为逐次记录实际拥有者。旧采样器曾因启动环境屏蔽 TERM、私有 cv2 不在临时 HOME 及日志路径未隔离导致清理超时或日志门槛失败；只对私有进程树解除信号屏蔽，以 PYTHONPATH 暴露 cv2，在私有运行目录单独读日志。系统总线不可用与 Qt 6.12.0/6.12.1 包差异仍有环境警告。
- 私有 KWin/Xwayland/Niri，Radeon 独立进程。含外部命令的复开首反馈 / 可编辑 / 首行 / 九行：Quick 93 / 117 / 189 / 568 ms，M1 67.8 / 72.8 / 256.3 / 564.2 ms。关闭后 PSS 155.4 / 73.2 MiB。新轻量 IPC 未用于该旧协议对照。M1 首开第二帧准备 581 ms，其中 chrome 517 ms，不能把低首反馈等同于首屏流畅。Quick 独立夹具使用空状态，日志里有首次读取不存在文件的警告。
- M0 独立版自然闲置 900 秒，SwapPss 45.1 MiB，唤醒时主缺页增加 757。外部发送至 IPC 92.8 ms，首帧反馈累计 202.8 ms，焦点累计 1197.6 ms。首帧后连续两次 poll 超时（443.324 + 530.575 ms，均无就绪描述符），第三次 20.584 ms 后 Wayland 可读，随后收到焦点及帧回调。第二帧准备 12.467 ms。由此把约 995 ms 空档定位在等待输入/回调，不是布局计算；不能由此区分外层虚拟输出、Niri 调度及其他系统因素。没有把额外定时唤醒当修复。实屏与同条件长闲置托管版未确认。

## M1 · 连接与配置交接（8abe7343、0dcebd1e）

[隔离日志和临时配置](bridge-evidence.tar.gz)。两条协议各有用途：独立 IPC 以一次请求一个连接地址匹配回执；托管通道只有一个生产者和一个有序管道，使用连接代次与递增序号，消息名前缀即状态域。子进程先发 hello:1:ordered-receipts 和 ready；主机接受后写 +v1:代次 和换行。无 hello 的旧子进程仍只收到 +，只发 + 的旧宿主也可继续用。无效版本不让出界面。ack 只表示命令已分派，绝不把超时当成“尚未执行”。

- 实跑具名私有 Shell：launcher → stop → quick → start → launcher，收到代次 1、2 首次回执。重映射前后采帧，第二次打开有图标、分类和实际结果。重新绑定的 rail、inset、ranks、look、bell 只跟随当前状态；不重发动作。旧子进程走 legacy。非预期退出保持 Quick，不自动循环重启。
- 私有管道观测：1 万条构造排名跨多次 8192 字节读取；旧序号被丢弃、无效 JSON 收到 reject，超过 4 MiB 的行只丢本行，后续心跳与退出正常。用临时行转发在真实子进程首个 ack 前插入旧代回执，宿主忽略后接收正常 ack；将 hello 替换为未知版本时保持 Quick。这两处是人为注入，不是生产环境故障。四次隔离日志门槛通过。
- 离线执行 `afloat-native --stage-config 新目录` 只复制 settings.json、layout.json、launcher.json 中存在的文件。待写入方静止后再取，不能把多文件读取视为跨文件事务。临时目录为 0700，验证可解析，整目录不覆盖发布。以 AFLOAT_STATE_DIR 指向私有临时目录，两次搬移后未知字段、禁用项、旧分区、重复时钟和实例设置逐字节一致；已有目的地、损坏输入均拒绝发布。不替换真实数据桶、不包含剪贴板与排名、不能当全桌面备份。

## M7 · 独立桌面候选与发布回退（隔离演练）

隔离私有会话中的完整原生桌面候选（`afloat-native --shell`，不启动 `qs`/QML）及其发布、回退演练，证据见[独立桌面候选](shell/candidate-session.md)。仍不接管真实登录入口、锁屏与会话认证；日用启动入口、用户快捷键与真实配置桶未改。

```fish
# 候选会话入口（仅隔离会话；必须提供发布根）
env AFLOAT_DEPLOY_ROOT=<deploy-root> \
  scripts/isolated-session.sh scripts/isolated-niri-run.sh --command \
  scripts/afloat-native-session
# 发布根管理（只用 /usr/bin/python3，root 为普通目录）
/usr/bin/python3 native/deploy.py --root <deploy-root> status --json
/usr/bin/python3 native/deploy.py --root <deploy-root> install <bundle-dir>
/usr/bin/python3 native/deploy.py --root <deploy-root> rollback-native
/usr/bin/python3 native/deploy.py --root <deploy-root> rollback-quick
```

- `scripts/afloat-native-session` 仅接受隔离 Niri 会话（否则退出 2），按 `<root>/mode` 决定：`native` 启动 `current` 指向的 `afloat-native --shell`（写 `~/.config/niri/afloat-hotkeys.kdl` 与 include，`flock` 单宿主锁），`quick` 直接 `exec scripts/afloat-session --quick`。不循环重启，异常退出返回子进程状态供重启恢复。
- `native/deploy.py` 把校验过 `SHA256SUMS` 的发行包原子装入 `releases/<id>`，`current`/`previous` 与 `mode` 均临时名+`os.replace`。激活前用目标二进制 `--inspect-config` 只读探测配置：不兼容时保留原 `current`/`mode` 与配置（退出 1），不删除任何 release 或配置/备份。`rollback-native` 校验并交换到 `previous`；`rollback-quick` 仅写 `mode=quick`，全部 release、指针、配置、备份与用户新增字段保留。回退不是删配置。
- 实测（隔离）：旧版 `1a72bba6` 与候选互相切换，旧版可读新版写入的配置，配置字节在回退前后一致；篡改包、不可读配置、future bundle 均拒绝激活且 `current`/`mode` 不变；`rollback-quick` 后候选入口执行 Quick 会话入口。真实物理多屏、实屏与 PAM 锁屏未在本轮验证。

## M8 · 原生锁屏核心（隔离验证）

独立候选 `afloat-native --shell` 在 `ext_session_lock_manager_v1` 可用时成为唯一会话锁拥有者（托管模式不请求锁，lock 路由返回 `managed-by-quick`）。证据见[原生锁屏核心](shell/lock-screen.md)：`ext-session-lock-v1` 每输出锁面、独立 `afloat-native-pam` helper（libpam，`AFLOAT_PAM_SERVICE` 默认 `passwd`，`AFLOAT_PAM_CONFIG_DIR` 缺省为可执行文件旁 `assets/pam.d`）、`lock.lock`/`lock.unlock`/`lock.isLocked`（路由 23 → 26）、启动锁一次性标记与同会话重载跳过。

- 只有 helper 返回成功才发送 `unlock_and_destroy`；`lock unlock` 只清输入/取消未提交的准备，不释放锁；锁态桌面 IPC 与旧式 `quit` 返回 `error locked`。进程崩溃、SIGTERM、升级或回退都不解除合成器锁；本包隔离实测 SIGKILL 后外层保持黑屏、回退旧版 `1a72bba6` 仍锁定、新版本重新 `lock` 接管后仍需 PAM 才能解锁。
- 认证失败/超时/helper 缺失均失败关闭并保持锁定；密码只经 stdin 管道传给 helper，主进程与 helper 都不记录。发行包新增 `afloat-native-pam`（含 `.NEEDED`）与 `assets/pam.d`；`scripts/afloat-session`、`scripts/afloat-native-session` 与日用入口未改。
- 隔离验证使用 `pam_permit.so`/`pam_deny.so` 私有配置目录，未触碰真实 PAM/faillock、真实锁屏登录入口、`lock-test.qml`、宿主机硬件或真实配置桶。真实 PAM 认证、实屏锁屏、多输出锁面、睡眠恢复与会话动作菜单（注销/休眠/重启/关机）留待后续工作包与用户安排的实机检查。

## M8b · 锁屏动作栏与独立会话命令（隔离验证）

在锁屏核心之上补齐独立模式的会话操作：锁屏右下三枚 68×48 按钮（挂起/关机/注销，与锁控同基线），首次激活进入待确认、再次激活执行、`Esc` 取消，状态行显示「确认…？」/「已请求 …」/「会话操作失败」，在途或不可用按钮禁用；支持指针点击与 `Tab`/`Shift+Tab`/`Enter`/`Space` 键盘操作，按钮聚焦时字符与 `Backspace` 仍进入密码输入。命令与 Quick `SessionServiceLogic` 一致（`loginctl terminate-session <XDG_SESSION_ID>`、`systemctl suspend|reboot|poweroff`），单在途、无 shell、`posix_spawnp` 异步回收；不新增可直接触发的 IPC 路由。证据见[锁屏动作栏与独立启动器会话命令](shell/session-actions.md)。

- 独立启动器注入五条内置命令（锁屏/睡眠/重启/关机/注销）：`cmd-lock` 直接请求手动锁，`cmd-suspend` 直接执行，`cmd-reboot`/`cmd-shutdown`/`cmd-logout` 走原生 `Confirmation` 确认幕布（250 ms 武装延迟，失败保留幕布可重试，`Esc` 取消）；托管模式继续由 Quick 下发 `commands:`/`cover:` 并保持原 stdout 协议。
- 隔离验证：全部使用假 `systemctl`/`loginctl` 桩，未触发真实挂起/注销/关机/重启；锁屏动作栏 6/6、失败重试 2/2、单在途 2/2、键盘 4/4、无会话 ID 2/2、启动器命令 6/6、启动器锁定 3/3；锁屏 M8 场景回归与托管 18/18、旧版 6/6 全部通过。真实系统会话动作按实机检查清单由检查者执行。
