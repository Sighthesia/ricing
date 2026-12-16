# 区域 1 预研 · 壁纸波纹转场、音乐覆盖层与频谱/节拍（AC-11 视觉、AC-14 前半）

> **状态**：只读预研与差距盘点，**未实现任何视觉或产品代码**。本文是交接文档 [neon-deepseek-handoff.md](neon-deepseek-handoff.md) 第 5 节「区域 1」允许范围内的准备产出；波纹 Shader/渲染表面、音乐覆盖层视觉与频谱动效曲线均留给前沿模型做第一版奠基。

## 1. Quick 现状与可复用语义

### 1.1 节拍追踪链路

```
PipeWire default sink monitor (或 AFLOAT_BEAT_FILE)
  → BeatTrackerWorker (PipeWire thread / file replay)
  → SampleRing (SPSC, 65536 float mono)
  → aubio_tempo("complex", 2048, 512, 44100)
  → BeatTracker (Qt QObject/QML_ELEMENT)
  → SpectrumService.qml
  → Media 组件 / 媒体弹层 DockzoneSpectrum
```

**纯算法层（`plugin/src/beattracker.cpp`）**

- 常量：`kSampleRate = 44100`、`kHopSize = 512`（约 11.6 ms）、`kBufSize = 2048`、`kTempoMethod = "complex"`、`kAnalysisIntervalMs = 10`、`kRingCapacity = 1 << 16`、`kReconnectMinS = 1.0`、`kReconnectMaxS = 5.0`、`kHealthySessionS = 5.0`、`kSinkKey = "default.audio.sink"`、`kStreamName = "afloat-beat"`。
- `SampleRing`：原子读写索引的 SPSC 环形缓冲（`write/read/available/reset`），生产者是 PipeWire/文件回放，消费者是 10 ms 定时器中的 `analyze()`。
- 输入路由：监听 PipeWire metadata 的 `default.audio.sink`，从 JSON 风格字符串中抽取 `name`（`sinkNameFromValue`），连接默认 sink monitor。链路断开后按 1–5 s 退避重连；稳定 5 s 后重置退避；默认 sink 切换会重开流。文件模式由 `AFLOAT_BEAT_FILE` 指定（f32 mono 44100），按真实时间逐 hop 回放，结束后 `reportActive(false)` 并退出循环。
- 分析：ring 中凑够 ≥ 512 样本就读一个 hop 进 `m_in`，调用 `aubio_tempo_do`；仅当 `m_out->data[0] > 0` 时以 `aubio_tempo_get_bpm(m_tempo)` 报告一拍。**没有每 hop 的连续 BPM 更新**，只在拍点回报。

**Qt 耦合点（剥离清单）**

| 耦合点 | 当前用途 | 无 Qt 替代方向（仅评估，未实现） |
| --- | --- | --- |
| `QObject` / `QML_ELEMENT` / Q_PROPERTY / signals | 暴露 `bpm/active/beat` | 普通 C++ 类 + 回调 sink（`onBeat(double bpm)`、`onActive(bool)`） |
| `QMetaObject::invokeMethod(..., Qt::QueuedConnection)` | 工作线程向 owner 排队回报 | `eventfd` 或线程安全队列 + 主事件循环 drain（沿用 native 的 `eventfd + jthread + Snapshot` 模式） |
| `QElapsedTimer` | 文件模式按墙钟节流、阶段计时 | `std::chrono::steady_clock` |
| `QString` / `qEnvironmentVariable` | 读取 `AFLOAT_BEAT_FILE` 与日志 | `std::string` / `getenv` / 自有 trace |
| `QLoggingCategory` | 诊断日志 | native trace/日志函数 |
| `std::thread` + PipeWire `pw_main_loop` + `spa_source` timer | 采集与分析线程 | 保留；或改为可注入样本源接口，便于隔离验证和本地回放 |
| aubio C 库（`new_aubio_tempo` / `aubio_tempo_do`） | 复音拍点估计 | 仍依赖外部 C 库，或由前沿模型决定是否换算法；**不在本预研起版** |

**接口草案（语义评估用，非实现承诺）**

- `BeatTracker` 生命周期：`start()` / `stop()`；状态查询 `bpm()`、`active()`；事件 `beat(double bpm)`、`bpmChanged`、`activeChanged`。native 侧应把状态与事件转成自有事件循环里的快照/回调，避免在 PipeWire 线程直接触碰渲染或 Wayland 状态。
- 输入源可抽象为 `SampleSource`（PipeWire default sink monitor / 文件回放 / 测试样本流），追踪器只消费固定格式 mono f32 44100 样本；输出队列应有界，掉帧时丢弃旧拍而不是阻塞采集线程。
- 依赖评估：当前 `native/meson.build` 只依赖 `[noctalia_ui_codecs_dep, gio-unix-2.0, threads, libpulse]`；直接移植需新增 `aubio` 与 `libpipewire-0.3` 的构建/运行依赖评估，或暂继续由外部采集/分析桥提供数据。**留给前沿模型定依赖边界，本文不改 meson。**

### 1.2 `SpectrumService.qml` 与拍点消费

- **音频柱（可视化值）**：`SpectrumService` 以 cava 子进程生成 24 根柱（`bars=24, framerate=30, autosens=1, sensitivity=100, 50–12000 Hz, monstercat=1, noise_reduction=77, raw ascii 0..100`），`_parseFrame` 解析 24 个值；同时把 `_reportedPulse *= 0.85`，连续 18 帧全零进入 idle。
- **拍点来源（双路径）**：`Loader` 异步加载 `services/spectrum/BeatTrackerCpp.qml`（`import Afloat.Beat; BeatTracker {}`）；失败则回退 `scripts/beat_tracker_bridge.py`（可由 `AFLOAT_BEAT_TRACKER_CMD` 覆盖）。两者都把拍点交给 `_acceptBeat(timestamp, bpm)`：若 `root.isIdle` 则丢弃该拍；否则直通 `_reportedBpm`、置 `_reportedPulse = 1` 并发出 `beat()`。
- **监听与生命周期**：`_registeredCount` 控制 `_shouldRun`；cava 退出后 1500 ms 重启（上限 3 次），桥进程退出后 2000 ms 重启（上限 5 次）。这些是进程级健壮性策略，native 若内建采集线程应改为重连退避与错误可见，不照搬“崩溃重启”。
- **拍点消费**：
  - `modules/bar/widgets/Media.qml` 的频谱条：`DockzoneSpectrum` 监听 `SpectrumService.values`，`Connections onBeat → spectrumBand.triggerWave()`，`waveDuration = bpm > 0 ? clamp(240, 1200, round(60000 / bpm)) : MotionTokens.beatWave`。
  - `modules/bar/BarPopupActions.qml` 媒体弹层同理使用 `mediaSpectrumService` 与 `mediaSpectrumWaveDuration`。
  - `DockzoneSpectrum.qml`：24 值镜像为 48 根柱；每根宽 `slotWidth * 0.42`、圆角 0、高度 `usableHeight * amplitude`；`waveX` 用 `NumberAnimation(Easing.OutQuad)` 从 `-waveWidth` 扫到 `width + waveWidth`；`waveBoost = exp(-offset²)` 高斯增强；默认 `barColor #765BFF` 34% 透明，`waveColor/glowColor/glowSurface` 叠加 `GlowBleed` 边缘光晕；`triggerWave()` 在 reduced-motion、不可见或宽度 ≤ 0 时直接返回。
- **与节拍时钟规范的已有差异**：`references/beat-clock.md` 记录了 aubio 按估计周期排网格导致的间隔阶梯漂移（实测 143 BPM 出现 537/534/312 ms 段），并给出 `visualClock` 方案：最近 6 个间隔中位数折到 280–1000 ms（≥3 个间隔起算，首次锁定需 ≥16 个间隔），不逐拍纠相、丢弃行程 < 85% 的拍，且 sweep 时长不由 `60000/bpm` 派生。**Quick 当前 `waveDuration` 仍按 `60000/bpm` 计算**。native 采用逐拍间隔还是连续钟/中位数时钟，需要前沿模型与视觉方案一起定。

### 1.3 壁纸揭示与多屏切换

- `modules/lazerbar/WallpaperBackground.qml`（832 行）：
  - 每屏一个 `PanelWindow`：`WlrLayershell.layer: WlrLayer.Background`、`namespace: "afloat:wallpaper"`、`exclusionMode: Ignore`、透明背景。首帧由主题地板 `Rectangle { color: Services.Color.mSurface }` 防黑/白闪。
  - 两个固定 `Image` 槽（`settledSlot` / `incomingSlot`，0/1，`asynchronous: false`、`cache: false`），`sourceSize` 按 `SlotLogic.sourceSize`，解码预算 `maxDecodePixels = 8 * 1024 * 1024`（每槽约 8 Mi 像素）；`wallpaperFillMode` 映射 `crop/fit/stretch/tile/center`。
  - `WallpaperReveal` 借用 `incomingImage` 作为 `sourceItem`：`ShaderEffectSource` 采纹理，`ShaderEffect` 把 `wallpaper.frag.qsb` 限制在圆的外接矩形内；`revealAnimation` 半径 `0 → coverRadius`（启动用 `MotionTokens.wallpaperBootReveal / BootRevealEasing`，实时切换用 `wallpaperSwap / OutCubic`）。
  - 完成时 `promoteIncoming()` **同步交换两槽角色**而不重新赋 `source`，只清空被释放槽；失败走 `discardIncoming()`；reduced-motion 走 `settleDirectly()` 直接提升，无圆。`beginWallpaper()` 中断前一次 reveal 时先 `promoteIncoming()`；A→B→A 时直接复用槽。
  - 揭示原点是 `Services.WallpaperService.revealOrigin`（读后 `Qt.callLater` 清空）；`WallpaperReveal.js` 提供 `coverRadius(originX, originY, w, h)`（到最远角）与 `localOrigin(point, screenX, screenY, w, h)`（点击点不在该屏则用屏中心）。
  - 调色板提取由 `ColorService.revealStarted() / revealCompleted()` 门控约 1.6 s，避免在揭示过程中抖动；`bootReady` 由 `BootLogic.isReady(finishedBootScreens, currentBootKeys())` 与 `settingsReady` 绑定；屏键为 `<name>@<x>,<y>,<w>x<h>`。
  - 启动锁衔接：`adoptStartupLock()` 让锁屏接管启动揭示；`settleBootWithoutCircle()` 处理无需圆形的启动；`BarSeamFillets` / `BarSeamState` / `SeamOcclusion` 挂在壁纸背景 surface 上；无配置/空路径/错误/空图像由 `BootLogic.bootOutcome` 分类（reveal / empty / error / reduced-motion / unchanged）。
- `modules/lazerbar/WallpaperReveal.qml` + `wallpaper.frag`：
  - 输入 `sourceItem` 是同一 scene graph 中**不直接绘制**的槽；`ShaderEffect` 只在圆外接框内合成。
  - GLSL 440 uniform：`radius, origin, extent, offset, viewport` 与 `sampler2D source`；`coverage = clamp(radius - distance(p, origin) + 0.5, 0, 1)`，输出 `texture(source, p / viewport) * (opacity * coverage)`。
  - `wallpaper.frag.qsb` 是预编译产物（注释命令 `qsb --qt6 --qsbversion 64 -o wallpaper.frag.qsb wallpaper.frag`）；native 没有 Qt/qsb 运行时，若采用自有 GL 程序需自行管 shader 源码/编译缓存与失败回退。

### 1.4 音乐覆盖层（实际文件为 `OsuMusicOverlay.qml`）

仓库中**没有** `modules/lazerbar/MusicOverlay.qml`；对应实现是 `modules/lazerbar/OsuMusicOverlay.qml`（110 行）：

- `Item`，`340 × 130`；`open()` / `close()` 驱动 `openProgress`，动画用 `MotionTokens.outSoft`（medium/fast）；非 reduced-motion 时 `Translate.y = -4 * (1 - openProgress)`。
- 内容：92 px 封面矩形（无封面时显示 "osu!" 占位），标题 + 艺术家两行 `Text`，下一行 `MusicControlButton`（shuffle / previous / play-pause / next / playlist），底部 4 px `progressTrack`，主题色 `LazerTheme.musicGold`。
- 宿主是 `modules/lazerbar/TopBar.qml` 中独立 `PanelWindow id: musicWindow`：固定 340×130、透明、`anchors` top/bottom 随 `bar.position`，`margins: bar.height + 4`，`right` 贴 `statusWindow.implicitWidth + safetyGap`；`mask: Region { item: musicOverlay.openState || openProgress > 0 ? musicOverlay : null }` 控制点击区域。
- 数据/动作绑定：`MediaControlService` 的 `title/artist/playbackState/progress/canGoPrevious/canTogglePlayback/canGoNext`，`screenScope.shuffleActive`，`MediaService.previous/playPause/next`。
- 协调：`screenScope.activeOverlay === "music"` 与 `overlayCoordinator.request/ownerClosed("music")`；与同文件的 `tooltipWindow`（150×48 两行 tooltip）共用窗口管理路径。

> 上列内容是现有 Quick 的行为契约与尺寸/数据来源事实，不是 native 的视觉设计稿。native 是否需要独立 overlay surface、如何复用现有 overlay coordinator、封面解码与遮罩策略均由前沿模型定。

## 2. Noctalia 当前提供的渲染原语

### 2.1 已编译进 `afloat-native` 的 `lib/`

| 能力 | 文件 | 可用接口/事实 |
| --- | --- | --- |
| 渲染后端与扩展 | `lib/render/backend/render_backend.h`、`gles_render_backend.h` | `drawRect`、`drawImage(RenderImageDraw)`、`drawGlyph`、`drawSpinner`、`drawFullscreenTexture`、`drawFullscreenTint`、`drawFramebufferBlur`、`createFramebuffer/bindFramebuffer`、`clear`、`setBlendMode`、`setScissor`、`extension<T>()`（`RenderExtension` 扩展点）。GLES 后端内置 `RectProgram / ImageProgram / GlyphProgram / SpinnerProgram / BlurProgram` 及全屏纹理/色调程序。 |
| Shader 程序 | `lib/render/core/shader_program.h` | `ShaderProgram` 编译/绑定/设置 uniform 的底层封装；是否要新增自定义 fragment program 及如何经 `RenderExtension` 接入，需另行奠基。 |
| 自定义绘制节点 | `lib/render/scene/custom_draw_node.h` | `CustomDrawNode::draw(RenderBackend&, const CustomDrawContext&) const`；上下文含 `surfaceWidth/surfaceHeight`、`pixelScaleX/Y`、`Mat3 transform`、`opacity`、`width/height`。 |
| 图片节点 | `lib/render/scene/image_node.h` | `ImageNode` 支持 `TextureId`、`tint`、`radius`、`border`、`fitMode(Stretch/Cover/Contain)`、`scrim`、`saturation`、`monochromeTint`、`alphaMaskTint`、`textureWidth/Height`。 |
| 纹理与解码 | `lib/render/core/{texture_handle,texture_manager}.h`、`lib/render/texture/*`（`async_texture_cache`、`shared_texture_cache`）、`lib/image/*` | `TextureHandle`/`TextureId`；`AsyncTextureCache` 后台解码；`SharedTextureCache` 共享租约；`ImageDecoder`、`image_resize`、`image_orientation`、`image_effects`、codecs。 |
| Surface 生命周期 | `lib/wayland/surface.h` | `setSceneRoot`、`setOverlayNode`（scene 之后按 surface 坐标绘制）；`setConfigureCallback`、`setPrepareFrameCallback`、`setUpdateCallback`、`setFrameTickCallback`、`setScaleChangedCallback`、`setOutputChangedCallback`；`holdFirstFrameUntil(FirstFrameGate)`；`setInputRegion`、`setOpaque`、`setDebugName`；`requestUpdate/requestUpdateOnly/requestLayout/requestRedraw/requestFrameTick/renderNow`、`discardPendingFrameCallback`；`renderTarget()`；分数缩放/viewporter 与 `tessellate*`。 |
| 渲染与动画 | `lib/render/core/{renderer,render_context}.h`、`lib/render/animation/*` | `renderScene(target, sceneRoot, overlay)`、`renderScale/bufferScale`、`ScaledRenderer`；`AnimationManager` / `MotionService` 等动画驱动。 |

### 2.2 未链接但可参考的上游实现

- 壁纸：`src/shell/render/{wallpaper_types.h, wallpaper_node.h, wallpaper_mask_node.h, programs/wallpaper_program.h, programs/wallpaper_mask_program.h}` 与 `src/shell/wallpaper/wallpaper.{h,cpp}`：
  - `Wallpaper` 用 `LayerSurface` + `LayerShellLayer::Background`（KDE 用 `Bottom`），四边 anchor、`exclusiveZone = -1`、`setClickThrough(true)`，按源不透明性 `setOpaque`；管理 `switchWallpaperTo` / `loadWallpaper` / `beginWallpaperChange` / `startTransition`（随机或 `syncTransitions` 同步）/ `startTransitionAnimation` / `finishTransition` / `promotePendingWallpaper` / `discardPendingWallpaper` / `redirectActiveTransition` / `runQueuedWallpaper`。
  - `WallpaperProgram` 有 `kTransitionCount = 12`，每转场独立 GLES2 程序；`config_types.h` 的 `WallpaperTransition` 为 `Fade, Wipe, Disc, Stripes, Zoom, Honeycomb, Vortex, Pixel, Diamond, Golden, Melt, Crt`；`WallpaperMaskNode` / `WallpaperMaskProgram` 用不透明 texel 把已绘内容挖掉后 overlay 绘制；启动转场 `transitionOnStartup` 从透明 Color 过渡到图。
  - 这些源不在 `native/meson.build` 的 `noctalia` 编译集合中，当前 `afloat-native` 不链接；仅作为参考，不意味着可直接复制或已具备依赖。
- 频谱：`src/shell/render/{audio_spectrum_node.h, fancy_audio_visualizer_node.h}`（`AudioSpectrumNode::setSpectrumValues(std::vector<float>)` + `AudioSpectrumStyle`；`FancyAudioVisualizerNode` 32 bands 上传纹理）；`src/pipewire/pipewire_spectrum.h`（FFT `kFftSize = 4096`、`addChangeListener(bandCount, cb)`、`frameRateHz = 60`、`lowerCutoff/upperCutoff/noiseReduction/smoothing`、`feedSamples/processFrame`、`idle()`、`values(ListenerId)`）。均未链接。
- 节拍：Noctalia 上游 **没有** aubio/beattracker/beat 相关实现（源码搜索无命中）；节拍算法只能来自 Quick `plugin/src/beattracker.*` 的无 Qt 剥离或新方案。
- 锁屏（仅与本区域共享 surface/启动门控知识）：`src/shell/lockscreen/lock_screen.{h,cpp}` 等未链接，见区域 3 预研文档。

## 3. Native 现状与缺口

- `native/` 所有 surface 目前都是 `OVERLAY`：`bar.cpp:1194`（`afloat-native-bar`）、`cards.cpp:294`（`afloat-native-notifications`）、`controls.cpp:1540`（`afloat-native-controls`）、`panel.cpp:1566`（`afloat-native`）；**没有 `LAYER_BACKGROUND` 表面**，没有壁纸绘制/解码/双槽/揭示逻辑，也没有 `WallpaperService` / `ColorService` 等价物。
- 没有自定义 shader 管线使用记录；没有 `ImageNode` 壁纸路径（图片能力目前只用于图标/封面等小图）。
- 没有 aubio、PipeWire 频谱/节拍采集、`SpectrumService` 等价数据源，也没有节拍时钟/连续 BPM 更新。
- 没有音乐覆盖层窗口、封面播放控制条或 overlay coordinator 的音乐页；现有 `panel`/`controls` 是设置/控制面板，不等价于 340×130 常驻音乐覆盖层。
- `native/meson.build` 依赖仅 `[noctalia_ui_codecs_dep, gio-unix-2.0, threads, libpulse]`；未链接 `libpipewire`/`aubio`，也没有 Qt/QML/qsb 运行时。

## 4. 缺口清单（待前沿模型奠基）

- [ ] **壁纸基础表面**：每输出一个 `LAYER_BACKGROUND`（或兼容层）surface，四边 anchor、`exclusiveZone = -1`、空输入区域、笔记本/输出热插拔与缩放变化处理；是否复用 Noctalia `Surface`/`LayerSurface` 需定架构。
- [ ] **壁纸图像管线**：路径→缩略/全尺寸解码→GPU 纹理→两槽管理；`crop/fit/stretch/tile/center` 填充映射；8 Mi 像素/槽预算与失败回退；与 native 已有 codecs 的关系。
- [ ] **揭示渲染**：圆形揭示是自定义 GL program、离屏纹理还是节点裁剪；shader 编译/缓存、bounding box 裁剪、覆盖半径与原点映射；**这是视觉/渲染奠基，本文不设计**。
- [ ] **多屏切换状态机**：屏幕键、启动靴门控、壁纸选择与点击点归屏、同步/异步 promote、A→B→A 复用、中断与错误回退、reduced-motion。
- [ ] **主题地板/调色板**：首帧防黑底板；壁纸取色时机（Quick 约 1.6 s 门控）与非阻塞实现；native 尚无颜色服务。
- [ ] **节拍后端**：是否新增 aubio/PipeWire 依赖，或保留外部采集桥；无 Qt 的 `SampleSource/BeatTracker` 接口、重连退避、无回调跨线程渲染访问。
- [ ] **频谱柱数据源**：cava 等价 FFT 分频（24 或更多频带）、刷新率/平滑、无音频时的 idle 语义；禁止用静态/随机近似冒充真实频谱。
- [ ] **节拍呈现**：逐拍 wave 扫过还是连续 `visualClock`（中位数/漂移处理）；sweep 时长、幅度、衰减、reduced-motion；**曲线参数留给前沿模型**。
- [ ] **音乐覆盖层**：native 是否复现 340×130 常驻卡片、独立 surface 的定位/遮罩/输入区域/焦点/overlay coordinator、封面圆角与进度条样式；**视觉设计与宿主方案留给前沿模型**。
- [ ] **性能门禁**：逐帧只改 shader uniform/动画节点，不逐帧改 surface 尺寸/图层/不透明性/输入区域/模型；预编译程序与预热；避免全屏重复解码与纹理上传。

## 5. 多屏无黑帧切换约束

1. **每屏独立 surface 与槽**：以稳定屏键（name + 位置 + 尺寸）维护每输出状态；输出热插拔/重排时只重建该输出，不重建全部壁纸 surface。
2. **先绘后提，永远保留不透明底板**：首帧先渲主题地板，不等壁纸解码；新图解码+纹理上传完成前旧图持续显示。揭示期间底板不能移除，避免 shader coverage 外露黑/白。
3. **切换不销毁重建 surface**：新图就绪后在已有 surface 内交换角色/绘制；不得为了切换而临时 unmap/remap 或改 layer-shell layer/anchor/exclusive zone/opaque，这些会触发 configure/重分配并产生可见闪断。`setOpaque` 与输入区域按 surface 生命周期设定，不逐帧翻转。
4. **同步交接**：双槽提升只交换槽索引/持有权，不重新赋 `source`；旧槽延迟到下一帧不再被引用后释放。A→B→A 直接复用仍持有的槽。
5. **真实就绪信号**：启动等待用图像解码/纹理提交完成信号与设置就绪，不用定时器猜；输出在就绪前保持地板。启动门控与 Bar/Lock 的现有 `holdFirstFrameUntil(FirstFrameGate)`、`startupLock` 语义需在 native 侧设计，不能照搬 Quick 属性名。
6. **揭示原点与每屏中心回退**：透明点击层/壁纸触发点要映射到具体输出局部坐标；命中屏用该点，其他屏用各自中心；半径取到该屏最远角的距离。点击点不在任何屏/无点击时使用中心。
7. **缩放与分数缩放**：源尺寸按输出尺寸与设备像素比解码并做预算限制；纹理过滤/viewporter 必须对齐表面像素尺寸，避免分数缩放下的模糊或 1px 接缝；接缝圆角叠层不得引入新的半透明洞。
8. **不阻塞主循环**：解码与取色在后台完成，Wayland 线程只做纹理交换/提交；避免在首帧路径做同步全尺寸解码或全图取色。
9. **降级与幂等**：缺配置/空路径/图像失败/解码超时回到主题底板或上一张有效图；切换请求幂等，快速连续切换只保留最新目标并正确提升当前中间态。
10. **隔离验证边界**：涉及 mapped surface 的验证使用隔离 Niri/Xvfb 私有多屏 Profile，且不启动第二个实屏 `qs`；真机多屏只能在用户安排下验证。

## 6. 交回前沿模型的边界

- 本文只完成：节拍链路与无 Qt 剥离线、壁纸揭示/双槽状态与 `wallpaper.frag` 语义、`OsuMusicOverlay` 数据与宿主事实、频谱柱/拍点消费、Noctalia 已链接原语与未链接参考清单、native 缺口与无黑帧约束。
- **未做 / 禁止在本区域自行起版**：壁纸波纹 Shader 与渲染表面、音乐覆盖层视觉/布局设计、频谱/节拍动效曲线或参数调校、任何产品 QML/C++ 改动、构建依赖改动。
- 下一步需前沿模型先回答：壁纸 surface/纹理/转场程序归属；是否引入 aubio/pipewire 依赖及节拍时钟模型；频谱柱与音乐覆盖层的视觉/宿主契约。确定后再拆分实现工作包并按门禁推进。

## 7. 只读证据索引

- `plugin/src/beattracker.hpp`、`plugin/src/beattracker.cpp`
- `scripts/beat_tracker_bridge.py`、`services/spectrum/BeatTrackerCpp.qml`、`services/SpectrumService.qml`
- `modules/bar/DockzoneSpectrum.qml`、`modules/bar/widgets/Media.qml`、`modules/bar/BarPopupActions.qml`
- `modules/lazerbar/WallpaperBackground.qml`、`modules/lazerbar/WallpaperReveal.qml`、`modules/lazerbar/wallpaper.frag`
- `modules/lazerbar/OsuMusicOverlay.qml`、`modules/lazerbar/TopBar.qml`
- `modules/lazerbar/WallpaperReveal.js`、`modules/lazerbar/WaveRevealLayers.qml`、`services/RipplePulseService.qml`
- `.agents/skills/lazer-motion-perf/SKILL.md`、`.agents/skills/lazer-motion-perf/references/beat-clock.md`
- 上游只读：`native-launcher/deps/noctalia/lib/render/**`、`lib/wayland/surface.h`、`src/shell/render/**`、`src/shell/wallpaper/**`、`src/pipewire/pipewire_spectrum.h`、`src/config/config_types.h`
- `native/meson.build`、`native/main.cpp`、`native/bar.cpp`、`native/cards.cpp`、`native/controls.cpp`、`native/panel.cpp`（确认全部 layer 为 `OVERLAY` 且无壁纸/节拍/覆盖层实现）
