# M1 · 启动器与原生混音器共用反馈

启动器的点击闪白和外圈辉光已拆成共用绘制逻辑（fdbcdacd）。下图来自原生混音器，不是 Quick 对照，也不是设计稿。

|默认|关闭辉光|减弱动效|
|---|---|---|
|![静音点击带外发光](on.png)|![只闪白](off.png)|![直接切换](reduced.png)|

静音按钮点击后持续 800 ms 衰减。关闭 appearance.flashGlowEnabled 后只保留闪白。开启 AFLOAT_REDUCED_MOTION=1 后直接更新状态，不闪、不回弹。

## 音量轨道（6d0808c0）

|来源|变更时|稳定后|
|---|---|---|
|初始 62% → 点击到 80%|![点击后](flash.png)|![80%](after.png)|
|外部调音到 48%|![外部调音后](external.png)|![48%](settled.png)|

[初始帧](before.png) · [衰减中](fade.png) · [日志、减弱动效连续采样与托管重连记录](evidence.tar.gz)

只在音频服务回报新数值时触发；光效跟随已填区域，轨道以中心为基准从 1.015 倍回落，耗时 220 ms，不缩放指针热区。减弱动效下，静音与点击调音各自的三张采样图逐字节相同；外部调音的两张也相同。离散采样不能证明帧间行为或实屏延迟。

## 复查条件

- 用 isolated-session.sh、isolated-niri-run.sh --command 和 scripts/native-lab/controls-session.sh 启动私有 D-Bus、Niri/Xvfb 1280×800、PipeWire 和虚拟 Studio 输出。深色、1×、顶栏在上。只在此会话启动 afloat-native --shell 并发送 volume。
- 在独立轮次分别点击 (932,156) 静音、(1116,171) 调音。通过 pactl 回读 Studio，再用 pactl set-sink-volume studio 48% 从服务端改变音量。用 grim 采集对应区域。坐标仅适用于该布局。
- 发行包 6d0808c0：afloat-native 的 SHA-256 为 eb0ba8cb8bd0167cb4ab763248f4793b1b57cbbe7c349b641872d50ae8bf33f5，SHA256SUMS 中 81 项校验通过。另起具名隔离 Shell，托管 Native → Quick → Native；代次 1、2 分别收到首次回执，完整日志门槛通过。环境警告见原始日志。
- 本轮不放行整个 AC-03。仍需在真实设置入口等路径验证输入法、滚动、焦点交还等共用行为。
