# 原生频谱、节拍与媒体视觉验证记录

对应规格：[`.specs/native-spectrum-beat.md`](../../../.specs/native-spectrum-beat.md)（AC-11 频谱/节拍、AC-14 前半）。

## 验证环境与命令

- 隔离 Niri/Xvfb（1280×800，1× 与 1.25× 各一轮）、私有 D-Bus、完全隔离的 `HOME`/XDG 目录；PipeWire 场景另起私有 `pipewire` + `wireplumber`（禁用 `hardware.audio`/`bluetooth`/`video-capture`）与 `studio`/`headset` null-sink，只用 `paplay --device=studio` 播放测试音，不触碰宿主机音频设备、真实 `~/.config/afloat/*` 或日用启动入口（`qs -c afloat`、`binds.kdl`、`misc.kdl`、`Afloat/Native/mode`）。
- 临时实验室脚本 `/tmp/spectrum-lab/`（`run.py`、`gen_audio.py`、`mpris_fixture.py`、`realhost.py`，未入库）：`run.py` 经私有 stdin/stdout 协议驱动 `afloat-native --managed-shell` 并以 `grim` 截图；`gen_audio.py` 生成 16 s f32le mono 44.1 kHz 测试音（每秒切换双频和弦 + 0.5–12 s 每 0.2 s 间隔的 120 BPM 低频鼓点，15.6 s 淡出）；`mpris_fixture.py` 在私有总线提供 `org.mpris.MediaPlayer2.medialab`（Signal Wave / Afloat Lab / Spectrum Sessions，每秒推进 Position）。
- 真实 Quick 宿主（`qs -c afloat` + `AFLOAT_NATIVE_MODE=desktop`）经 `NativeBridge.qml` 托管新二进制，同样在隔离会话内运行 `scripts/check-shell.sh --all`；旧版 `1a72bba6` 二进制（`../artifacts/launcher-1a72bba6/afloat-native`）用相同宿主做兼容回归。全程未新增或运行任何自动化测试套件。

```bash
# 构建
cd source && source ../env.sh && meson compile -C ../neon-build/build -j 2

# 隔离会话实拍（每个场景使用新的输出目录）
env AFLOAT_NATIVE=$(realpath ../neon-build/build/afloat-native) \
  scripts/isolated-session.sh scripts/isolated-niri-run.sh --command \
  /usr/bin/python3 /tmp/spectrum-lab/run.py remote-file <out-remote>
# local-file / remote-file-light / reduced 同上；scale125 前加 env AFLOAT_LAB_SCALE=1.25
# pipewire 需私有音频服务：
env AFLOAT_NATIVE=$(realpath ../neon-build/build/afloat-native) \
  scripts/isolated-session.sh scripts/isolated-niri-run.sh --command \
  scripts/native-lab/controls-session.sh /usr/bin/python3 /tmp/spectrum-lab/run.py pipewire <out-pw>

# 真实 Quick 宿主门禁（旧版兼容时 AFLOAT_NATIVE 指向 launcher-1a72bba6）
env PATH=/usr/bin:/bin:/usr/local/bin:$PATH \
  PYTHONPATH=/home/Sighthesia/.local/lib/python3.14/site-packages \
  AFLOAT_NATIVE=$(realpath ../neon-build/build/afloat-native) \
  scripts/isolated-session.sh scripts/isolated-niri-run.sh --command \
  /usr/bin/python3 /tmp/spectrum-lab/realhost.py <out-host> spectrum
```

## 验收结果

- **C1 引擎、节拍与生命周期**：`AFLOAT_SPECTRUM_FILE` 回放 16 s 测试音时 `spectrum_source mode=file` → `spectrum_idle idle=0`，逐拍输出 `spectrum_beat`（`remote-file` 30 拍、`local-file` 28 拍、`light` 28 拍），前几拍 `bpm=120.14 wave_ms=499.4 seen=0..2`，`seen>=16` 后锁定中位数约 `121.8–121.9 bpm`、`wave_ms≈492–500`；文件耗尽的 `spectrum_file_end hops=1378` 紧接 `spectrum_idle idle=1` 并停止发布。关闭 `showAudioSpectrum=false` 后不再出现 `spectrum_source`/节拍；重新启用（`mediaMinWidth=300`）立即 `spectrum_source mode=file` + `idle=0` 重启；`look reduce=1` 停采，`look reduce=0` 再次重启。私有 PipeWire 场景以 `paplay --device=studio --client-name=Player --stream-name=Music` 真实播放：`spectrum_source mode=pipewire`、`media_state players=1 playing=1`、`idle=0`，29 拍 `bpm=118.96..122.12`、`wave_ms≈491–505`，EOF 后 `idle=1`、退出时 `spectrum_stop`，全程 0 次 `spectrum_reconnect`。`reduced` 场景 `look reduce=1` 时无任何 `spectrum_source`/节拍（仅 `media_remote`、`popup_open`）。
- **C2 顶栏胶囊与节拍波前**：深色远端媒体双行歌词胶囊下 48 柱镜像紫频谱（y+3..h-3、x+29..w-35）与文字互不遮挡；0/70/140/210/300/400 ms 六帧可见白亮波前从左扫到右并带柱外光晕，400 ms 回到基线；EOF 空闲后柱消失、胶囊与文字保留；`showAudioSpectrum=false` 无频谱带；`mediaMinWidth=300` 胶囊变宽、柱展开且波前可见；浅色主题对应紫柱（accent α.54）与深色墨迹波前，可读性正常；`reduced` 下顶栏与弹层均无频谱，弹层 40 px 频带收起（面板高度 352 px，带频谱时 396 px）；1.25× 下顶栏 1280×105 物理像素（1024×48 逻辑）与弹层 475×507 物理像素缩放一致、无裁切或重叠。`x+25` 的 3 px 进度条填充与节拍 wash/tick 光晕随脉冲衰减（静止帧与 1.25× 画面核对）。
- **C3 媒体弹层频谱带**：弹层宽 380 逻辑像素；深色全功能 380×396（标题区下 40 px 频谱带 + 进度条 + 运输 + `netease-web` + 两行歌词）、本地单行 380×340、本地+远端合并两行 380×396、空闲 380×396（频谱淡出、有媒体时频带槽保留）、浅色 380×396、`reduced` 380×352（频带收起）、1.25× 475×507。所有元素无重叠，频谱帧通过 `requestUpdateOnly()` 刷新不打断空气中的波前（弹层重建保留 `SpectrumView` 波前状态）。
- **C4 构建、门禁与旧版兼容**：`meson compile -C ../neon-build/build -j 2` 退出码 0（仅 `[2/2] Linking target afloat-native`）；真实 Quick 宿主新二进制加载 `NativeBridge.qml` 后日志见 `[native] mounted desktop v1 1`、`bar layout/fullscreen/devices/hint/notices/calendar/media/wallpaper subscribed 1`、`first receipt 1`，原生侧 `spectrum_source mode=file`、`bar_layout height=48 …` 与节拍正常，会话内 `scripts/check-shell.sh --all` 退出码 **0**（`no QML errors, no service failures`，478 条环境告警忽略）；旧版 `1a72bba6` 在同一宿主下正常挂载且只订阅 `bar layout`，无新增订阅、零 `reject`、单栏无重叠，`scripts/check-shell.sh --all` 同样退出码 **0**（469 条环境告警忽略）。桥接协议未新增通道或命令：频谱配置仅作为既有 `bar-layout:` 的可选 JSON 键（缺省 `showAudioSpectrum=true`、`mediaMinWidth=180` 夹 0..600），旧宿主不发送时保持默认。
- **隔离与边界**：所有运行使用临时 `HOME`/XDG、私有 D-Bus/Niri/Xvfb/PipeWire/MPRIS 与临时音频；未触碰日用启动入口、`lock-test.qml` 或真实配置；未新增自动化测试。已知视觉行为：本地/远端媒体存在但音频空闲时弹层保留固定 40 px 频带槽（频谱淡出），与固定带布局一致；无媒体时整条弹层收起。完整时序与日志摘录见 [`spectrum-beat.txt`](spectrum-beat.txt)。

![深色全功能胶囊、节拍波前逐帧、弹层（远端/本地/空闲）](spectrum-beat.png)

上排：深色远端双行歌词胶囊（左）与 0–400 ms 节拍波前逐帧；下排：媒体弹层（远端+歌词、本地单行、空闲频带淡出）。

![浅色、私有 PipeWire 实采、减弱动效与 1.25× 分数缩放](spectrum-beat-modes.png)

上部：浅色主题顶栏、波前、弹层与私有 PipeWire 真采（active、波前、EOF 空闲、弹层）；下部：减弱动效（无频谱、频带收起）与 1.25× 缩放弹层/完整顶栏。
