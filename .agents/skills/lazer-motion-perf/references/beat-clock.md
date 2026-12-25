# 进程内拍点频谱与动态宽度同步

覆盖 Afloat Native 进程内音频频谱、节拍 wave 与顶栏 `media` 胶囊宽度联动的架构、保护护栏及已排除的替代方案。

## 当前实现架构（进程内，无外桥）

Afloat Native 在单进程内完成全部音频采集、FFT、节拍检测与绘制，无外部脚本桥接、无额外子进程：

1. **采集与分析工作线程**（`native/spectrum.cpp`）：
   - 通过 `libpipewire` 直连默认输出监控（`PW_KEY_STREAM_CAPTURE_SINK = "true"`，`44100 Hz` 单声道 `F32`，hop `512`，无锁单生产者/单消费者 `SampleRing`）。
   - 监听 `pw_metadata` 的 `default.audio.sink`，切默认音频输出设备时自动重连；异常断连走 `1s → 5s` 指数退避（稳定运行超过 `5s` 重置退避）。
   - 每 10ms 消费完整 hop，每 1/30s（30 Hz）计算 24 频段 Hann 窗基-2 FFT（`kFftSize = 2048`，`50–12000 Hz` 对数分频 + 噪声门控 + 连续 18 帧静默归零进 `idle`）。
   - 同时把每个 512 采样 hop 喂给进程内 `aubio_tempo`（方法 `"complex"`，窗 `2048`，hop `512`，`44100 Hz`）。静默态（`idle == true`）下忽略 aubio 残余节拍，不唤醒空载 shell。
   - 快照通过 `eventfd` 通知主 `poll` 循环；有拍点或刚进静默态后继续以 30 Hz 发布 `1.5s` 尾部快照，让主线程平滑衰减完 `m_pulse` 与淡出动画后再彻底静默。

2. **直驱节拍与 wave 时长估算**（`native/spectrum.cpp` `Spectrum::Impl::recordBeat`）：
   - 非静默态每收到一个 aubio 拍点，立即置 `m_pulse = 1.f`、递增 `m_beatSerial`、记录 `m_bpm = aubio_tempo_get_bpm(tempo)`。
   - `waveDurationMs()` 的计算规则：累计记录 `>= 16` 个有效拍间隔（`80ms < gap < 3000ms`）后，取最近 6 个间隔的中位数并八度折叠到 `280–1000ms`；热身不足 16 拍时回退到 `foldOctave(clamp(60000.0 / bpm, 240.0, 1200.0))`。

3. **Wave 前沿保护与零分配渲染**（`native/spectrum_view.h` `SpectrumView`）：
   - `mount()` 一次性构建 48 根镜像 `Box` 频谱柱与 48 个 SDF `RectNode`（`outerShadow = true`）前沿光晕，`update()` 每帧只更新已有节点的位置、高度与颜色，零节点重建。
   - **`<85%` 行程防打断护栏**：`native/bar.cpp` 在检测到 `m_beatSerial` 递增时调用 `spectrumView.triggerWave(micros(), clamp(float(sp.waveDurationMs()), 240.f, 1200.f))`；`SpectrumView::triggerWave()` 检查当前在途 wave 进度 `t`，**只要 `0 <= t < 0.85f` 就直接丢弃新拍**，保证高频抖动拍点永远不会把一条亮波从中间掐断。

4. **动态频谱宽度随 `media` 胶囊每帧同步**（`native/bar.cpp`，commit `db8118a2`）：
   - 切歌或播放态变化导致顶栏 `media` 槽位弹性缩放时，若频谱宽度只在布局重建时更新，频谱柱会在胶囊变形期间被硬裁或瞬跳。
   - 布局阶段记录 `mediaBandOffsetX = textX - x` 与 `mediaBandRightPad = 12.f`；每帧槽位变形推进时，立即按胶囊实时宽度 `sw` 同步频谱根节点尺寸：
     ```cpp
     if (sm->key == "media" && spectrumView.mounted()) {
         if (auto *band = spectrumView.rootNode())
             band->setSize(std::max(1.f, sw - mediaBandOffsetX - mediaBandRightPad), band->height());
     }
     ```

## 已试过且排除的路线（勿重踩）

以下方案均在真实曲目（例如 4:57、143 BPM 实录，全程 680 拍中位 420ms，但出现三段 7–8 秒 1.27×–1.28× 与 0.74× 非倍频漂移）上实测并否决：

- **长窗口众数直方图（64 间隔、12ms 桶）+ 12s 持续确认**：纸面稳定，但节拍权重随配器变化时，会把过期周期死锁最多 12 秒，真实切段反而不跟音乐。
- **独立定时器逐拍纠相（偏差超半周期即 `restart()`）**：5 分钟触发 198 次重启，tick 间隔在 255–847ms 剧烈跳变，直接制造肉眼可见的乱闪。
- **仅 4 个样本就首锁周期**：实测把 413ms 曲目误锁成 567ms；因此当前代码要求 `intervalsSeen >= 16` 才切入中位数估算。
- **低分辨率频谱包络自相关（24 柱 @ 30fps）**：带宽过粗，相关峰低且频繁落入次谐波（半速），配器一换同样漂移。
- **重型离线/神经网络节拍器（madmom / BeatThis 等）**：不满足常驻桌面外壳的零外部运行时与低 CPU 约束。

## 诊断与离线重放

- **离线喂入整曲 PCM 验证算法**：`native/spectrum.cpp` 内置文件模式，不依赖实时音频设备即可精准复现同一段素材：
  1. 用 `ffmpeg -i <track> -f f32le -ac 1 -ar 44100 /tmp/track.f32` 解码单声道浮点流；
  2. 设置 `AFLOAT_SPECTRUM_FILE=/tmp/track.f32` 与 `AFLOAT_SPECTRUM_TRACE=1` 启动隔离会话；
  3. 检查 `spectrum_beat`（`bpm=... wave_ms=... seen=...`）与 `spectrum_idle` 日志，一眼分清是音频流/拍点问题还是顶栏布局问题。
- **实时会话排查**：开启 `AFLOAT_SPECTRUM_TRACE=1` 后观察 `/tmp/afloat-native.log` 中的 `spectrum_source`、`spectrum_reconnect`、`spectrum_beat`、`spectrum_idle`；检查 `media` 胶囊切歌变形时频谱宽度是否随 `sm->w.current` 平滑伸缩且无 wave 截断。
