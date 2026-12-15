# Afloat Native · 可逆替换候选

[Neon 迁移交接：当前基线、首个任务与隔离复现](../../.specs/native-neon-handoff.md)

当前：[启动器直达原生设置与实拍](preferences/README.md) · [字体并行与冷开长帧](pressure/README.md) · [首开分帧与同口径 GPU 复测](cold/README.md) · [独立历史与原生确认](ownership/README.md) · [应用、命令、图标及快捷键](behavior/README.md) · [搜索框、首屏与剪贴板实拍](parity/README.md) · [可搬移发行包与交接验证](release.md) · [混音器闪光、辉光与轨道反馈实拍](feedback/README.md)。历史：[启动器动效并排实拍、Radeon 与闲置对照](motion/README.md)。[可逆替换、完整进程树和历史换页对照](replacement/README.md)。单屏可用 `scripts/afloat-session --launcher` 或 `--desktop` 交接，实验入口默认仍为 Quick。前版：[托盘与混音器](controls/README.md)、[独立顶栏](shell/README.md)。
仪器实测：[AMD Radeon 硬件对照](radeon.md)；下方历史记录为软件渲染。

原生二进制无参数仍是独立启动器，`--shell` 为独立顶栏与服务实验，并非完整登录会话。不要与日常 Shell 叠加运行。基线 `166f2555e581878757deed0de7b90b69b669006d`，原生历史测量版 `4b47e759`。早期测量与限制见[记录](measurements.md)。

## 硬件对照

在有 AMD、Intel 或 NVIDIA 渲染设备访问权的终端运行 `scripts/native-lab/compare.py`。默认使用仓库父目录下的 afloat-native 和 noctalia-assets，也可设置 AFLOAT_NATIVE 指定构建产物。依赖下列构建和采样环境，另需 kwin_wayland 和 Xwayland。新结果在父目录 results/时间戳/ 下，或指定 AFLOAT_RESULTS。

使用私有 D-Bus、KWin 虚拟输出和独立 Xwayland 承载 Niri，应用仍使用 Wayland，不改日常配置。直接用 KWin 虚拟输出承载 Wayland winit 时曾出现配置加载但没有帧交换；改用 Xwayland 父窗口后有了真实交换记录。Xvfb 路径保留作软件参考。硬件检查以客户端日志为准，不能推断物理显示器的实际呈现时间。默认做两轮交替冷开、预热首开、立即复开；--rounds 1 可缩短，--idle 为各预热进程额外闲置 900 秒。只有两端渲染器一致、目录一致且收到焦点和首屏事件才写 comparison.txt。中途中止时参看每个子目录的 data/shell.log。

## 构建

当前版本还需 `libpulse` 开发文件（Arch：`libpulse`）。只有集成模式的音量控件启动服务连接，兼容 PipeWire 的 Pulse 服务；私有音频夹具依赖见[控件说明](controls/README.md)。

从仓库根执行。以下是开发构建，开发目录以软链接引用资源；发行请使用 [release.py](release.md)，不要只复制可执行文件。

```fish
git clone --depth 1 --branch v5.7.0 https://github.com/noctalia-dev/noctalia.git /tmp/noctalia-src
env JOBS=2 native/build.sh /tmp/noctalia-src /tmp/afloat-stage
set -gx AFLOAT_NATIVE /tmp/afloat-stage/build/afloat-native
```

- Linux，C++23，Meson ≥1.1、Ninja、Python 3、pkg-config、Wayland scanner。Arch 包：`gcc meson ninja python pkgconf wayland wayland-protocols libglvnd mesa freetype2 fontconfig cairo pango harfbuzz libxkbcommon glib2 nlohmann-json stb librsvg libwebp libjxl`。本次缺的两个头文件包用 pacman 数据库的 SHA-256 校验后只解包到临时目录；这种方式在构建命令的 env 后另加 `CPATH=/path/to/stage/usr/include PKG_CONFIG_PATH=/path/to/stage/usr/share/pkgconfig`。
- [Noctalia v5.7.0](https://github.com/noctalia-dev/noctalia/tree/e0a4374110154eda3c0d012f70a4e375f0f33a27) 的 `lib/` 与 codec pack 直接链接；构建期仅在私有导出中应用输入样式补丁，并引入 `src/system` 的图标解析器和键文件读取器。[来源及集成](release.md)。遵循其 [UI 阶段约束](https://github.com/noctalia-dev/noctalia/blob/v5.7.0/ARCHITECTURE.md)，依赖取自 [lib/meson.build](https://github.com/noctalia-dev/noctalia/blob/v5.7.0/lib/meson.build)，不需要 [完整桌面依赖](https://github.com/noctalia-dev/noctalia/blob/v5.7.0/BUILDING.md)。
- 宿主提供标识、资源根、解码器注册、poll、输入与 text-input-v3、GIO 应用索引、IPC 和 Layer Shell 角色。上游负责 Wayland 连接、EGL/GLES、文本、场景图、虚拟列表和异步纹理。分类表从 Afloat JS 提取，图标来自原工程和系统；字体走系统 sans-serif，可设 AFLOAT_FONT。未复制系统字体、主题或安装第三方组件。MIT、Wuffs、Tabler、协议和头文件声明见 [NOTICE](NOTICE.txt)，不是完整二进制再发行许可审计。

## 只在隔离桌面运行

需要 Niri、Xvfb、dbus-run-session、grim、xdotool、python-psutil、python-gobject，QML 对照还需 Quickshell，输入法观察需 fcitx5 与拼音。完整 Shell 参照需把已构建 Afloat/Beat 插件的上级导入根加到 QML_IMPORT_PATH。下面每次输出目录必须是新路径。

```fish
env AFLOAT_LAB_BIND=1 scripts/isolated-session.sh scripts/isolated-niri-run.sh --command python3 scripts/native-lab/capture.py /tmp/afloat-scenes
env AFLOAT_LAB_SCALE=1.25 scripts/isolated-session.sh scripts/isolated-niri-run.sh --command python3 scripts/native-lab/capture.py /tmp/afloat-ime ime
scripts/isolated-session.sh scripts/isolated-niri-run.sh --command python3 scripts/native-lab/capture.py /tmp/afloat-launch activate
env AFLOAT_INDEX_FAIL=1 scripts/isolated-session.sh scripts/isolated-niri-run.sh --command python3 scripts/native-lab/capture.py /tmp/afloat-fail
env AFLOAT_MATCHED=1 scripts/isolated-session.sh scripts/isolated-niri-run.sh --command python3 scripts/native-lab/sample.py native /tmp/process-native 5 900
env AFLOAT_MATCHED=1 scripts/isolated-session.sh scripts/isolated-niri-run.sh --command python3 scripts/native-lab/sample.py qml /tmp/process-qml 5 900
python3 scripts/native-lab/report.py /tmp/process-native /tmp/process-qml
```

采样参数依次为 native/qml/full、目录、就绪后等待秒数、关闭后闲置秒数。冷进程用 0 5；完整 Afloat 用 full 及 12 5，不设 AFLOAT_MATCHED。AFLOAT_WARM=1 为独立原生离屏预热，不属于默认方案。抓帧默认索引延迟 3000 ms，设 AFLOAT_INDEX_DELAY_MS=0 可看正常路径；AFLOAT_REDUCED_MOTION=1 查看减弱动效。activate 模式排除所有真实应用，仅保留一个创建私有临时标记的条目。

无参常驻；同一私有环境内用同一二进制的 open、toggle、close 和 quit 经 XDG_RUNTIME_DIR/afloat-native.sock 通信。quit 或 SIGTERM 退出清理端点；采样与抓帧命令负责退出客户端和独立 Niri/Xvfb，私有总线随命令结束。隔离器保留日志目录供排查，确认进程已退出后可删除本次输出及 isolated_runtime 指向的临时目录。不要清除其他会话的 socket。
