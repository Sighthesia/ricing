# 原生控件与启动器首开 · 2026-12-14

**继续独立迁移，日常保留 Quick。** 原生顶栏可处理托盘和音量，不必再为这些操作挂一个 QML 宿主。预绘降低了第一次展开的长帧，但不能消除刚启动就触发的卡顿。Quick 热复开仍更早显示九行应用。下一步建议迁移通知，并保留原版作为对照；不涉及锁屏、PAM 或会话接管。

## 交互证据

私有 D-Bus、Xvfb 内的 Niri 和独立 PipeWire，使用真实指针路由、快捷键、grim 截图与服务回读。设备是虚拟设备，托盘为可操纵的协议夹具，不是宿主耳机或日常应用。

|混音器打开|拖动、静音、切换默认设备后|
|---|---|
|![初始音量](audio-final.png)|![调节后音量](audio-adjusted.png)|

- 输出 Studio 从 62% 拖到 80% 并静音，默认输出切至 Headphones；麦克风 100% → 55%，Player 100% → 86%。由 `pactl` 独立回读。音量范围 0–150%，滚轮步进读 `controls.volumeStep`，中键静音。停止私有 Pulse 服务后[显示离线](missing.png)，重启后自动重连；不重放旧命令。应用音量指播放流，未验证真实音响、蓝牙或录音流。
- 已有 watcher 时其总线所有者保持不变；退出后 Native 接管。原先同步读取属性会卡住同一进程的第二次注册：watcher 已列出两条，顶栏只见一条。改为异步读取并校验请求序号后，两个对象均显示，收到 Activate、SecondaryActivate、Scroll 和菜单 602 clicked。移除客户端后菜单与图标一起消失。未覆盖总线进程重启、各家私有图标主题和全部深层菜单。
- 预览不取键盘，点击固定后才独占。跨入子菜单保留父行，Esc 先退子菜单再关闭；外部点击收起。Super+Space 从混音器转到启动器，退出后只余不取键盘的顶栏，原生进程退出后图层为空。浅色底栏 52 + 边距 8、减弱动效下复验弹层切换和跨年翻月。系统状态为只读，不是网络管理器。尚未实现多屏、设置热加载或完整启动器模式。

|托盘与子菜单|动态刷新 / 底栏日历|
|---|---|
|![菜单](tray-fixed.png)|![刷新后五行](tray-update.png) ![浅色底栏](light-next.png)|

## 同机测量

同一批 120 个系统应用，11 份目录散列相同。1280×800、1×、顶部留 48、普通动画、每轮独立 HOME 与缓存；接电、Mesa 26.3.1 llvmpipe，未清页缓存，未人为加压。Quick 为独立应用启动器，非完整桌面；Native 为集成顶栏与启动器。Quick 使用 Qt 6.12.1，日志有针对 6.12.0 编译的版本警告。此处没有可用 GPU；[旧版 Radeon 数据](../radeon.md)不能外推到本版。

下表按采集顺序。首开和复开均为 **命令发起至反馈 / 九行首屏 / 展开中最大相邻交换间隔**，单位 ms，已含 IPC 客户端时间（间隔本身不含）。焦点仅代理输入就绪；反馈、首屏均为交换事件代理，不是物理呈现。Quick 的 JS 回调和 Native 的 EGL 返回不完全同义。PSS 为关闭后约 3 秒的进程树 MiB。冷开各一次，预热各两次，不推断分位数。

|样本|就绪后等待|首开|复开|关闭 PSS|
|---|---:|---:|---:|---:|
|old1 · 上版|5 s|23 / 537 / 69|21 / 538 / 24|111.7|
|new1 · 新版|5 s|26 / 553 / 24|34 / 565 / 22|112.0|
|qml1 · Quick|5 s|376 / 606 / 30|40 / 307 / 18|562.5|
|qml2 · Quick|5 s|444 / 721 / 34|57 / 481 / 19|574.5|
|new2 · 新版|5 s|25 / 557 / 22|24 / 546 / 21|110.1|
|old2 · 上版|5 s|24 / 550 / 72|21 / 551 / 20|111.5|
|cold-old|0 s|266 / 614 / 252|22 / 537 / 21|105.6|
|cold-new|0 s|273 / 612 / 243|21 / 541 / 20|109.5|
|cold-qml|0 s|428 / 808 / 249|65 / 469 / 18|407.7|
|services1 · 最终版带服务|5 s|27 / 555 / 22|26 / 553 / 21|111.9|
|services2 · 最终版带服务|5 s|26 / 550 / 22|23 / 555 / 21|111.8|

上版 `fe6d6522`，新版 `3dffced7`，前九轮无托盘客户端与音频服务器。新版提前绘制图标变体及小字遮罩，预绘从 135 / 124 ms 增到 298 / 211 ms；第一行从 230 / 234 ms 提前到 166 / 166 ms，但九行首屏没变快。冷开禁用预绘。最后两轮 `5e3367a5` 加入异步托盘属性读取，连接两项托盘、两路输出、一路输入和一个播放流；进程启动到 ready 为 352 / 88 ms，不能据此断言启动耗时稳定。所有样本关闭时 SwapPss 为零；未重跑 15 分钟闲置，不能推断换页表现。

[日志与逐次时序](samples.zip)包含事件、进程树统计、散列及服务回读，不含应用名称清单。report.txt 的反馈、焦点、首行、首屏相对收到 IPC，需加 send→ipc 才能与表格对齐。Quick 在采集结束后收到 SIGTERM，Native 正常退出。复算时解包后从实验源码根执行 `python3 scripts/native-lab/report.py /path/to/unpacked/*/`。

## 复现

按[上级说明](../README.md)构建并设置 AFLOAT_NATIVE；实验交付产物为 `../afloat-native-controls`，旧版 `../afloat-native-shell` 未覆盖。另需 PipeWire、pipewire-pulse、WirePlumber、pactl、pacat、python-dbus、python-gobject。使用新的输出路径，命令在实验 worktree 执行。私有音频夹具会创建虚拟设备、播放静音流并启动托盘客户端，命令结束即清理。

```fish
env AFLOAT_MATCHED=1 AFLOAT_NATIVE_SHELL=1 AFLOAT_PREWARM=1 scripts/isolated-session.sh scripts/isolated-niri-run.sh --command scripts/native-lab/controls-session.sh env -u NIRI_SOCKET /usr/bin/python3 scripts/native-lab/sample.py native ../sample-controls 5 3
env AFLOAT_MATCHED=1 AFLOAT_NATIVE_SHELL=1 AFLOAT_PREWARM=1 scripts/isolated-session.sh scripts/isolated-niri-run.sh --command /usr/bin/python3 scripts/native-lab/sample.py native ../sample-empty 5 3
env AFLOAT_MATCHED=1 scripts/isolated-session.sh scripts/isolated-niri-run.sh --command /usr/bin/python3 scripts/native-lab/sample.py qml ../sample-quick 5 3
python3 scripts/native-lab/report.py ../sample-controls ../sample-empty ../sample-quick
```

冷启动将等待参数改为 0，原生另设 AFLOAT_PREWARM=0。交互观察可将第一条的 `env -u NIRI_SOCKET` 起至行尾换成 `bash --norc -i`，在该私有终端执行 `"$AFLOAT_NATIVE" --shell &`，用 xdotool 操作私有 Niri、grim 留图；结束执行 `"$AFLOAT_NATIVE" quit` 后退出该终端。不要在日常会话直接运行实验程序。
