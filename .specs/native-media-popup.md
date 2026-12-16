# M5 · 托管媒体弹层与歌词行（`bar-media:1`）

对应 `.specs/native-migration.md` AC-11 常规部分与 `services/MediaService.qml` / `services/MediaControlService.qml` / `services/NeteaseWebLyricsService.qml` / `modules/bar/widgets/Media.qml`，在托管模式下由 `NativeBridge.qml` 向原生顶栏与 `Flyout::music()` 同步轻量只读媒体快照（封面兜底与当前/下一句歌词），不包含频谱/音乐覆盖层等未奠基视觉；不读取真实播放器，不修改日用启动入口。

## 协议与边界

- **能力协商**：托管顶栏 `mounted` 后发送 `bar-media:1`。旧版 `1a72bba6` 不订阅，零报错、零副作用。
- **轻量只读快照**：`NativeBridge.qml` 仅在 `MediaControlService`（`title` / `artist` / `artUrl` / `playbackState` / `currentLyric` / `nextLyric` / `hasLyrics` / `hasMedia` / `playerName`）、`MediaService` 或 `NeteaseWebLyricsService` 的展示字段变化时发送 `bar-media:<JSON>`（`present`、`playing`、`title`、`artist`、`album`、`artPath`、`lyricLine`、`nextLyricLine`、`sourceIdentity`）。`artPath` 仅接受本地绝对路径或解码后的 `file://` 本地路径；不发送远程 URL、不逐秒推进度（进度继续由 `native/media.cpp` 本地估算并在 seek/play-pause 边界同步）。
- **本地优先、远端补充**：`Flyout::music()` 与顶栏 `media` 胶囊合并本地 MPRIS 播放器（`host.controls.player()`）与远端快照（`controls.remoteMedia`）；本地存在时以本地进度/传输控制为准，仅远端存在时展示只读的远端曲目、封面与歌词并保持传输按钮禁用。
- **封面与歌词渲染**：
  - 顶栏胶囊：有封面时在图标左侧绘制 22×22 本地封面；有歌词时上行显示当前歌词行（12px SemiBold），下行显示 `artist - title`（10px secondary）；无歌词时显示单行曲目标题/来源。无播放器与无远端媒体时宽度回落为 0、不占位。
  - 媒体弹层：封面仅从本地绝对路径加载；有歌词时在传输/进度区域下方追加 1–2 行歌词条（左侧 3px 强调条，当前行 14px SemiBold、下一行 12px secondary）；无歌词时高度为 0，不占空位；无播放器且无远端媒体时展示「暂无播放器」。
- **无高频刷新**：快照只在展示字段变化时发布，弹层收起或无媒体时不产生逐秒定时刷新。

## 验收条件

- [x] C1 **能力协商与旧版兼容**：隔离 Niri 中新版托管顶栏订阅 `bar-media:1` 并回读媒体状态；旧版 `1a72bba6` 不订阅且零报错；`scripts/check-shell.sh --all` 退出码 0。
- [x] C2 **顶栏媒体胶囊**：注入私有 MPRIS 播放器 / 私有远端媒体快照与本地封面后，实拍顶栏媒体胶囊展示封面、播放/暂停图标、歌词模式双行与无封面单行标题，切换歌曲不残留上一条脏数据。
- [x] C3 **媒体弹层**：实拍弹层封面、歌词条当前行/下一行、暂停态、无歌词收起不占位、无播放器退化；仅远端媒体时展示只读曲目且不显示可拖动进度。
- [x] C4 **整洁与隔离**：全程使用隔离 `HOME`、私有 D-Bus 与临时媒体桩，不触碰真实 `~/.config/afloat`、真实播放器或宿主机音频设备。
