# 独立模式媒体歌词（`afloat-native --shell`）

对应 `services/NeteaseWebLyricsService.qml` 与 `scripts/netease_web_lyrics_bridge.py`，为原生独立顶栏补齐媒体歌词：随顶栏媒体组件启停本地桥接进程，按 MPRIS 播放时间线推进当前/下一句，并在顶栏媒体胶囊、媒体弹层与覆盖层统一生效；托管模式继续使用 `bar-media:1` 快照，不重复启动桥接。

## 边界与行为

- **会话**：`native/lyrics` 以非阻塞子进程运行 `scripts/netease_web_lyrics_bridge.py`，读取其 NDJSON；脚本缺失、无 `python3` 或 `AFLOAT_NETEASE_WEB_LYRICS_DISABLE=1` 时静默停用并记录 `lyrics_bridge*` 事件。桥接进程异常退出按 2s→10s 退避重启，退出时 `SIGTERM` 回收并设置 `PR_SET_PDEATHSIG`。
- **协议**：镜像 Quick `NeteaseWebLyricsService`：`playbackState`/进度归一化、LRC 解析与翻译行、艺人分词匹配、多标签页仲裁（本曲播放中忽略其它曲目的暂停/停止快照）、暂停空元数据保持会话、15s 无新快照且无 MPRIS 佐证时清理、无 MPRIS 时按本地锚点外推、绑定 MPRIS 时取二者较大位置并夹到时长。
- **展示**：`Controls::mediaView()` 统一三路来源——托管远端快照、本地 MPRIS + 歌词会话、仅歌词会话（浏览器网易云 / YesPlayMusic）。顶栏媒体胶囊有歌词时主行显示当前行、副行 `artist - title`；媒体弹层在传输区下方显示当前/下一句；覆盖层与频谱共用同一 `has/playing` 判定。当前/下一行默认优先译文、无译文回退原文，媒体组件设置键 `lyricsDisplayMode`（`Translated` 缺省 / `Original`）已预留并生效，设置页控件后续接入；托管模式经 `MediaControlService.displayPrimaryLyric` / `displayNextLyric` 下发同一选择结果。歌词会话与当前 MPRIS 曲目元数据不匹配时保留会话但不显示歌词。
- **生命周期**：仅独立模式且顶栏布局含 `media` 时创建；配置热更新移除/加入媒体组件时同步停止/启动；托管模式与析构时回收。
- **发布**：`native/release.py` 随包附带 `scripts/netease_web_lyrics_bridge.py`。

## 验收条件

- [x] C1 **顶栏歌词胶囊**：隔离 Niri 独立 `--shell` + 私有 MPRIS（Aurora Lane / Lab Ensemble）+ 桥接推送同曲 LRC/译文，顶栏显示「第二句译文 / Lab Ensemble - Aurora Lane」，时间线推进后切到「第三句译文」（`lab-lyrics/runs/mpris-final/01-bar-lyric.png`、`04-flyout-advanced.png`）。
- [x] C2 **媒体弹层歌词条**：弹层显示当前行与下一行两行歌词条及强调条，随播放时间推进收起下一行（`mpris-final/03-flyout.png`、`04-flyout-advanced.png`）。
- [x] C3 **仅网页歌词会话**：无 MPRIS 时仅凭桥接快照展示标题、艺术家、歌词与只读控制（传输按钮禁用），顶栏与弹层均可见（`webonly-final/01-bar-lyric.png`、`03-flyout.png`）。
- [x] C4 **不匹配挂起**：MPRIS 播放 A 曲而桥接推送 B 曲时，顶栏与弹层保持 A 曲且不显示 B 曲歌词（`mismatch-1/01-bar-lyric.png`、`04-flyout.png`）。
- [x] C5 **译文优先与设置预留**：缺省显示译文，`widgetInstanceSettings.media:0.lyricsDisplayMode=Original` 时显示原文（`translated-2/`、`original-1/`）；托管模式下 `bar-media:1` 同样下发译文优先行（`managed-lyrics-4/`，`check-shell.sh --all` 退出码 0）。
- [x] C6 **进程与隔离**：日志出现 `lyrics_bridge_start` / `lyrics_payload`，退出无残留与报错；全程隔离 Niri / 私有 D-Bus / 临时状态目录，未触碰宿主配置与真实播放器。
