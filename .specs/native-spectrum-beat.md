# 区域 1 续 · 原生频谱、节拍与媒体视觉（AC-11 频谱/节拍、AC-14 前半）

> **状态**：已实现并验收（证据：[docs/native-launcher/shell/spectrum-beat.md](../docs/native-launcher/shell/spectrum-beat.md)）。覆盖 native 进程内音频采集与频谱/节拍引擎（PipeWire 默认 sink monitor 或本地回放文件）、顶栏 `media` 胶囊的镜像频谱带/进度条节拍脉冲、`Flyout::music()` 弹层频谱；不包含音乐覆盖层（`OsuMusicOverlay`）、壁纸取色/波纹 shader、`ColorService`。沿用 Quick `SpectrumService` / `DockzoneSpectrum` / `Media.qml` / `LazerTheme` 的视觉语义，字段与差异见下表。

## 1. 对照契约（Quick `SpectrumService.qml` / `DockzoneSpectrum.qml` / `Media.qml` / `LazerTheme.qml`）

| 项目 | Quick 行为 | Native 对应 |
| --- | --- | --- |
| 频谱数据源 | 外部 `cava` 子进程：`bars=24, framerate=30, autosens=1, sensitivity=100, 50–12000 Hz, monstercat=1, noise_reduction=77`，ASCII `0..100` 转 `0..1` | `native/spectrum.cpp` 内置 PipeWire monitor 采集 + 2048 点 FFT，24 个对数频带（50–12000 Hz），30 fps 发布；同一套 0..1 归一化与平滑/噪声门；不派生外部进程、不读 cava 配置 |
| 空闲语义 | 每帧脉冲 `*= 0.85`（`<0.01 → 0`）；连续 18 帧全零 → `isIdle=true`、`values` 清零、脉冲归零；频谱带 `opacity = isIdle ? 0 : 1`，但 `visible` 允许淡出期间保持到 `!isIdle` | 同一衰减、阈值与 18 帧计数；`isIdle` 状态持久；视觉带淡出 100ms（`fast`）后隐藏 |
| 节拍检测 | `aubio_tempo("complex", 2048, 512, 44100)`，`data[0] > 0` 报拍；首选进程内 `Afloat.Beat` 插件，失败回退 python 桥；`_acceptBeat` 在 `isIdle` 时丢弃该拍 | 进程内同参数 aubio；`beats` 计数与最新 bpm 经快照回到主线程；`isIdle` 时丢弃；不再启动 python 桥或独立进程 |
| BPM / 脉冲 | `bpm = get_bpm()` 直通；拍时 `_reportedPulse = 1`；`waveDuration = bpm>0 ? round(clamp(240,1200,60000/bpm)) : 400` | BPM 直通用于读数/兼容；**视觉时钟**采用 `.agents/skills/lazer-motion-perf/references/beat-clock.md`：最近 6 个拍间隔中位数（≥3 个起算）按八度折入 280–1000ms 作为 `waveDuration`（未锁定前回退 `60000/bpm` 夹取或 400ms）；连续拍若上一扫未走满 85% 行程则丢弃该次波前重启（脉冲仍触发），避免波前被拦腰截断 |
| 镜像柱 | `DockzoneSpectrum`：`values` 24 → `totalBars = 2*N`（左半 `N-1-i`，右半 `i-N`）；`slotWidth = width/totalBars`，柱宽 `max(1, slotWidth*0.42)`，`floorInset=3`，高 `usableHeight*amplitude`，`y = height - height - 3`，`x = index*slotWidth + (slotWidth-width)/2`，`radius=0` | `native/spectrum_view.h` 共享视图同样 48 根柱、相同几何公式与 `radius=0`，`clip` 到带矩形 |
| 强调与波前 | `emphasis = 0.8 + (1 - |i-center|/center) * 0.45`（center=`(totalBars-1)/2`）；`waveWidth = max(20, width*0.16)`；`waveX` 从 `-waveWidth` 到 `width+waveWidth`，OutQuad，时长 `waveDuration`；`waveBoost = exp(-offset²)`，`offset=(barCenter-waveX)/(waveWidth*0.5)`；`boost = clamp(waveBoost*waveStrength,0,1)` | 相同公式；OutQuad `1-(1-t)^2`；`triggerWave()` 在 reducedMotion / 不可见 / width≤0 时忽略 |
| 柱颜色 | `alpha = min(1, barColor.a*emphasis + waveBoost*0.85)`；`waveColor.a<=0 || boost<=0` 时保留 `barColor.rgb`，否则 RGB 线性混向 `waveColor`；柱可见 `height>0.5 && visible` | 相同；颜色 RGBA 以 `Color` 线性混合 |
| 柱波前光晕 | 每根柱 `GlowBleed{glowColor, spread=5, edgeAlpha=flashGlowEdge, opacity=waveBoost*glowPeakSweep(1)}`，仅在 `waveActive && waveBoost>0.02` 可见 | `RectNode` 外阴影（`outerShadow=true`, softness≈6.25, 填充 `glowColor` 按 `flashGlowEdge` 调 alpha）置于柱层下方，同可见条件与 opacity；不逐帧创建/销毁节点 |
| 顶栏胶囊频谱带 | `Media.qml` `spectrumBand`：左缘对齐文本列，右内边距 6，上下内缩 3，z=-1，`clip: true`；`visible = needsSpectrum && width>0 && height>0 && (opacity>0.01 || !isIdle)`，`opacity = isIdle ? 0 : 1`，宽度/透明度 `Behavior` 100ms/OutQuad | 在 `BarScene` 的 `media` 槽内、文本/封面之前挂载带节点；x=文本列起点（`x+29`），宽 `max(1, slot.width-35)`，上下各内缩 3，`clip`；`showAudioSpectrum !== false && !reduce` 才创建；宽度/透明度变化保留（不逐帧改 layer/尺寸），空闲淡出 100ms |
| 顶栏胶囊参数 | `barColor = light ? accent α.54 : accent α.72`；`waveColor = flashWash`；`glowSurface = barSurface`；`waveStrength = light ? 1.0 : 0.55`；`waveDuration = bpm 派生` | 同 barColor/glowSurface/waveStrength；`waveColor` 取宿主 `look.tick`（即 `flashWash`）或回退白色；`waveDuration = visualInterval`（见上） |
| 胶囊封面进度条 | 3px 斜切竖条（`barSlantShear` 当前为 0），高 `coverSize = barWidgetHeight-8`，圆心 1.5；底轨 `barIcon α.14`；整轨节拍 wash `barBeatTrackWash` opacity `pulse*0.3*1.6`；填充 `accent` 从下往上 `height*progress`；填充外侧 `GlowBleed`（`glowFor(accent, barSurface)`，`spreadX=5`, `spreadY=(barWidgetHeight-trackH)/2`, `edgeAlpha=flashGlowEdge`, opacity `beatGlow(pulse)=min(1,pulse*2)`）；填充 tick wash `barTickWash` opacity `min(1,pulse*0.3*1.8*barTickGain)` | 在胶囊 x+25（封面与文字之间）加 3px 竖条，高 `max(8, h-14)`，相同颜色/透明度公式与 `RectNode` 外阴影光晕；`progress` 取本地 MPRIS `position/length`（远端只读或无长度时为 0）；仅 `!reduce` 绘制节拍层 |
| 弹层频谱 | `BarPopupActions.qml` 媒体卡：`DockzoneSpectrum{height:40}` 铺于标题/艺人列底部；`barColor = light ? accent α.58 : accent`；`waveColor = flashWash`；`waveStrength = light ? 1.0 : 0.55`；`waveDuration = mediaSpectrumWaveDuration`；`onBeat → triggerWave()` | `Flyout::music()` 在封面/标题区下方增加 40px 频谱带（左右内边距 16），同颜色/强度/时长公式，`glowSurface=transparent`；拍事件触发波前；弹层高度随带增高 44px |
| 主题/减弱动效 | `LazerTheme`：`flashWash`、`glowFor(base,surface)`、`flashGlowEdge = light?1:0.7`、`glowOverlap = light?0:.75`、`barTickWash = light?paperWhite:flashWash`、`barBeatTrackWash = light?mix(accent,paperWhite,.72):flashGlow`、`barTickGain = light?1.75:1`；reducedMotion 时不注册频谱/不显示 | `native/spectrum_view.h` 同公式；托管模式 `light/accent/flashWash/glow` 来自宿主 `look:`（`Look.accent`、`Look.tick`、`Look.ink`），独立 `--shell` 用内置令牌与按时间明暗；`Look.reduce` 或 `AFLOAT_REDUCED_MOTION=1` 时停用采集与全部频谱/节拍视觉 |
| 配置 | `needsSpectrum = !reducedMotion && mediaSettings.showAudioSpectrum !== false`；`minPillWidth = mediaSettings.minWidth`（默认 180 夹 0..600） | `BarSettings` 新增 `showAudioSpectrum=true`、`mediaMinWidth=180`，从 `widgetInstanceSettings["media:*"]`（及 `widgetSettings.media`）投影；`media` 槽理想宽度 `max(基础值, mediaMinWidth)`；关闭或减弱动效时不启动采集 |

## 2. Native 设计

### 2.1 音频引擎（`native/spectrum.{h,cpp}`）

- `Controls` 持有 `std::unique_ptr<Spectrum> spectrum`（仅 `--shell` / `--managed-shell` 的 `Controls` 创建，不经过 launcher/`warm`）。`Controls::syncSpectrum()` 按 `config.contains("media") && config.showAudioSpectrum && !reduce` 启停后台线程；`reduce` 取宿主 `look.reduce`（已到达时）或 `AFLOAT_REDUCED_MOTION`；宿主 `look:` 变化与 `refresh(Control::Music)` 时重估。
- 后台线程沿用 `eventfd + jthread + Snapshot` 模板，不触碰 Wayland/渲染对象：
  - **采集源**：设置 `AFLOAT_SPECTRUM_FILE`（兼容 `AFLOAT_BEAT_FILE`）时按 f32le mono 44100 文件实时回放（按 `steady_clock` 节流，用于隔离/离线验证）；否则连接 PipeWire，`PW_KEY_STREAM_CAPTURE_SINK=true`、`PW_KEY_NODE_PASSIVE=true`、`PW_KEY_NODE_VIRTUAL=true`、`PW_KEY_NODE_LATENCY="512/44100"`，f32 mono 44100，`PW_KEY_MEDIA_ROLE=Music`；监听 `default` metadata 的 `default.audio.sink`，默认 sink 变更或断流时重开（1s→5s 退避，稳定 5s 重置）。
  - **分析**：SPSC 环形缓冲（65536 float）。每个 512 样本 hop 送入 `aubio_tempo("complex", 2048, 512, 44100)`，`out->data[0] > 0` 记一拍并取 `aubio_tempo_get_bpm`。每 ~33ms（30fps）用最近 2048 样本 Hann 窗 FFT（自实现 radix-2，无额外依赖），24 个对数频带取能量并做 dB 归一化、快速上升慢衰减（monstercat 近似）及噪声门（`noise_reduction=77` 语义：阈值以下归零），输出 `values[24]`。
  - **发布**：每帧在互斥锁下写最新 `Snapshot{values, idle, bpm, beats, active, ended}` 并写 `eventfd`；不在 PipeWire 回调里分配、不阻塞 RT 采集。主线程 `Spectrum::drain()` 读取快照：
    - 每新帧 `pulse *= 0.85`，`<0.01` 归零；`idle` 按 18 帧规则与清零规则维护。
    - 快照 `beats` 增加时若 `!idle`：`reportedBpm = bpm>0 ? bpm : reportedBpm`、`pulse=1`、`beatSerial++`；把拍间隔（主线程单调时钟）写入 6 项窗口，求中位数并按八度折入 280–1000ms 得 `waveDurationMs`（≥3 间隔；≥16 间隔前不锁定首值，仍用每拍间隔或回退值）。
    - 结束时 `active=false`；空闲态下 `animating()` 为假。
  - 日志：`spectrum_source mode=<pipewire|file>`、`spectrum_stop`、`spectrum_idle idle=<0|1>`、`spectrum_file_end hops=<n>`、`spectrum_reconnect reason=<...>`；`AFLOAT_SPECTRUM_TRACE=1` 时逐拍记录 `spectrum_beat bpm=<..> wave_ms=<..> seen=<n>`（`seen` 为已累计拍间隔数，中位数在 `seen>=16` 后锁定）。不输出路径或原始音频。
- 依赖：`native/meson.build` 增加 `dependency('aubio')`、`dependency('libpipewire-0.3')` 与源文件 `src/spectrum.cpp`。系统已具备（aubio 0.4.9、PipeWire 1.6.12）。

### 2.2 共享视图（`native/spectrum_view.h`）

- `SpectrumView` 持有根 `Node`（clip）、48 个柱 `Box`、48 个波前 `RectNode` 外阴影；`mount(Node &parent)` 幂等重建节点，`reset()` 在父场景销毁后丢弃节点指针而保留 `waveStart/waveDuration` 等节拍状态；`update(const Spectrum&, params)` 只更新柱的 position/size/fill/visible 与光晕 opacity/visible（不触发布局重建，不新建节点）。
- 颜色辅助：`spectrumMixStraight(a,b,t)`、`spectrumLighter(color,factor)`（HSV V 缩放）、`spectrumGlowFor(base,surface,light,enabled)`、`spectrumBeatGlow(pulse)=min(1,clamp(pulse)*2)`，与 `LazerTheme` 公式一致。
- 波前推进用 `micros()` 计算；`triggerWave(now, durationMs)` 若当前波前仍在进行且已走行程 `<85%` 则忽略，否则重置 `waveStart`/`waveDuration`。`update` 返回是否仍需动画帧（波前进行中或柱高/透明度仍在变）。
- 光晕 `RectNode` 使用 `.fill=withAlpha(glowColor, glowColor.a*edgeAlpha)`, `.radius=0`, `.softness=6.25`, `.outerShadow=true`，层级在柱之下；只在需要时 `setVisible(true)`。

### 2.3 顶栏（`native/bar.cpp` / `bar_state.*`）

- `BarSettings`：
  - `showAudioSpectrum`（bool，默认 true）、`mediaMinWidth`（默认 180，夹 0..600）；`project()` 取 `widgetInstanceSettings` 中首个 `media:` 键对应对象，否则 `widgetSettings.media`；字段类型不合法时回退默认。
  - `ideal("media")` 返回 `max(原基础宽, config.mediaMinWidth)`（歌词 190 时仍为 190）。
- `BarScene` 在 `layout()` 的 `id=="media"` 分支、文本/封面之前挂载 `SpectrumView`（`spectrumBand` 节点，clip，x = 槽 x+29，宽 `max(1, w-35)`，y=3，高 `h-6`？按胶囊区域 `top=3,bottom=3` 相对整栏高度 h 内缩 3：`y=3`, `height=max(0,h-6)`；与 Quick 的 `barWidgetHeight` 对齐）。
  - 仅当 `host.controls.spectrum` 存在、`config.showAudioSpectrum`、`!reduce` 且 `remote present || local player` 时可见/创建；`visible` 条件包含 `opacity>0.01 || !isIdle`。
  - 颜色参数在 `BarScene::prepare()` 内联计算（`hostLook`: accent=look.accent、flashWash=look.tick；否则内置 `lazer::accent`、白色；`surface=light?barLight:barDark`；`glowEnabled=config.flashGlow` 或 `look.halo.a>0`；`glowColor=spectrumGlowFor(accent,surface,light,glowEnabled)`）。
  - `sample/beat` 同步：`prepare()` 中若 `beatSerial != lastBeat` 调 `view.triggerWave(now, waveDuration)`；随后 `view.update(spectrum, …)`；`moving |= view.animating() || !spectrum->idle()`（有音频/波前/脉冲期间保持帧循环；空闲后停止）。`BarScene::prepare` 仍 `bar.requestRedraw()`。
- 胶囊进度条：在 `media` 槽新增持久节点（track/wash/fill/tick/glow）随 `layout()` 创建，`prepare()` 更新：
  - track `x+25, mid-trackH/2, 3, trackH`（`trackH=max(8,h-14)`）、`barIcon α.14`（`text` 色）；`progress = p && p->length>0 ? clamp(p->position/p->length,0,1) : 0`（本地 MPRIS 每秒推进，`Controls` 在媒体修订变化时请求帧更新，不触发布局）；
  - wash / tick 颜色与透明度按第 1 节公式；`reduce` 时 opacity=0；
  - glow `RectNode` 位于 fill 下方，opacity=`beatGlow(pulse)`，可见 `opacity>0.01`。
  - 位置与文字不重叠：胶囊图标/封面/文字坐标保持现状；track 落在封面右缘与文字起点之间（x+25..x+28），不改变命中区与槽宽度。

### 2.4 媒体弹层（`native/controls.cpp` `Flyout::music()`）

- 在封面/标题区（y≈14..92）之后插入 40px 频谱带（x=16, 宽=w-32, top≈y=102），其后进度条/运输/播放器行/歌词整体顺延 44px；`length` 相应增加 44；仅当播放器/远端媒体存在时显示。
- `Flyout` 成员 `SpectrumView mediaSpectrum` 与 `uint32_t mediaBeatSerial`；`rebuild()` 丢弃旧节点指针（`mediaSpectrum.reset()`，节拍波前状态保留），由 `music()` 调用 `mount()` 并定位；`prepare()` 中：
  - 若 `host.controls.spectrum` 可用且 `!reduce`：拍序号变化触发 `triggerWave`，调用 `update()` 更新柱与波前；`moving |= view.animating() || !idle()`；
  - 参数：`barColor = light ? withAlpha(accent,.58) : accent`，`waveColor=flashWash`，`waveStrength=light?1:.55`，`glowSurface=transparent`，`height=40`。
- `Flyout::prepare()` 现有 `reduce` 来自 `look.reduce`；`beatGlow`/`barTick*` 不涉及弹层；弹层无进度条节拍层（Quick 截图弹层进度为普通 accent 条）。
- 媒体修订（每秒进度）仍走 `refresh(Control::Music)` 重建；频谱帧通过 `Controls::dispatch` 调 `flyout->requestUpdateOnly()` 触发 `prepare()`，不设 dirty，不重建节点。

### 2.5 主循环与性能

- `Controls` 新增 `std::function<void()> onVisualUpdate`（频谱帧或媒体进度修订时调用）；`Controls::dispatch()` 在 `spectrum->drain()` 后若状态变化调用 `onVisualUpdate()` 和 `flyout->requestUpdateOnly()`；`Controls::tick()` 在 `media->revision` 变化时也调用 `onVisualUpdate()`（不返回 `changed`，避免 `barHost->tick()` 触发 `Bar::invalidate()` 全量布局）。
- `main.cpp` 在 `barHost` 创建后设置 `barHost->controls.onVisualUpdate = [&] { for (auto &b : bars) b->requestUpdate(); };`。
- 性能：频谱每 33ms 一次 wakeup；动画帧只在 `animating()`（音频活跃/波前/脉冲/淡出）期间保持 `requestUpdate()`；空闲时无额外帧循环。不在每帧修改 layer、anchor、surface 尺寸、输入区或 opaque；不在 prepare 中分配节点（除 `layout()`/`rebuild()` 重建外）。
- 多输出：每输出 `BarScene` 各有 `SpectrumView`，共享同一 `Spectrum` 快照与节拍序号；弹层独立视图。

## 3. 验收与门禁

1. 隔离 Niri/Xvfb（1280×800，1× 及 1.25× 各一轮）私有会话、私有 PipeWire/或 `AFLOAT_SPECTRUM_FILE` 回放生成的节拍+多频测试音（raw f32le mono 44100，含明确低频鼓点与中高频成分），使用私有 MPRIS 桩与私有封面，实拍并亲自看图核验：
   - C1 **引擎**：`AFLOAT_SPECTRUM_FILE` 下频谱柱随测试音 24 频带起伏、48 柱镜像正确；静音段 18 帧后 `isIdle` 淡出并停帧；`spectrum_beat`/波前时长符合稳定时钟（波前不被 <85% 行程打断）；默认 PipeWire 路径在隔离 pipewire + null-sink 中采集真实播放的测试音（不触碰宿主音频设备）。
   - C2 **顶栏胶囊**：媒体胶囊背景 48 柱频谱（颜色/强调/alpha、波前高斯增强与柱外光晕）、文本仍清晰可读；节拍时 3px 进度条整轨 wash、填充 tick 闪烁与外阴影光晕可见且按脉冲衰减；暂停/无媒体/歌词双行切换与 `showAudioSpectrum=false`/`reduce` 禁用。
   - C3 **媒体弹层**：`Flyout::music()` 显示 40px 频谱带，拍点触发波前扫过；弹层高度、进度/运输/播放器行/歌词位置不重叠；仅远端媒体时只读态仍显示频谱。
   - C4 **整洁/兼容/构建**：`scripts/check-shell.sh --all` 退出码 0 且无新增 QML/service 错误；`native/meson.build` 新依赖链接成功（`meson compile -C ../neon-build/build -j 2` 退出码 0）；旧版 `1a72bba6` 在新宿主下不订阅/不崩溃、零 `reject`，新子进程兼容旧宿主（无新桥命令，零协议变更）；全程隔离 `HOME`/私有总线/私有 PipeWire/临时音频，不触碰日用启动入口（`qs -c afloat`、`binds.kdl`、`misc.kdl`、`Afloat/Native/mode`）、`lock-test.qml`、真实 `~/.config/afloat/*` 或宿主机硬件；不新增自动化测试套件。
2. 证据文档 `docs/native-launcher/shell/spectrum-beat.{md,txt,png}` 并在 `docs/native-launcher/shell/README.md` 索引；与 Quick 原版（同测试音、同隔离会话）逐帧对比频谱柱倾向、波前、进度条闪烁与空闲淡出。

## 4. 边界与后续

- **未做**：音乐覆盖层（`OsuMusicOverlay`，独立 340×130 常驻窗口）、壁纸取色/`ColorService`/`wallpaper.frag`、Quick 的 `MarqueeLabel` 逐字删除/淡入动画、胶囊封面交叉淡入（仍为既有实现）、字体/像素级 emoji 及 `barSlantShear`（Quick 当前为 0，无斜切）。
- 频谱算法为 native 自实现 FFT，与 cava 的 C 实现/`monstercat` 细节非逐像素一致；验收以同源测试音的频带响应、空闲门控、视觉参数公式与 Quick 画面对照为准。
- 视觉时钟采用稳定中位数间隔与“<85% 行程不重启”保护，不做自由运行 `visualClock` 相位同步；BPM 读数仍为 aubio 估计直通。
- 进度条 `progress` 依赖本地 MPRIS 每秒位置/长度，远端只读媒体无进度（显示 0）；不实现弹层进度条的节拍光晕（Quick 弹层进度条无该层）。
- 采集要求当前会话有可用 PipeWire 或 `AFLOAT_SPECTRUM_FILE`；无音频服务/无文件时静默空闲，不影响顶栏其余功能。
