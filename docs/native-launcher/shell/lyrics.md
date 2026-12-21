# 原生独立媒体歌词

对应规格：[`.specs/native-standalone-lyrics.md`](../../../.specs/native-standalone-lyrics.md)。

## 实现概要

- `native/lyrics.h` / `native/lyrics.cpp`：独立模式的歌词会话。启动并读取 `scripts/netease_web_lyrics_bridge.py` 的 NDJSON 输出（HTTP `/push` 与 YesPlayMusic Unix socket 两个入口都由该脚本归一化），在主循环 `poll` 中 `drain()`，在 `Controls::tick()` 中 `update()` 推进时间线。行为对齐 Quick `NeteaseWebLyricsService.qml`：多标签页仲裁、暂停会话保持、15s 过期清理、绑定 MPRIS 时取媒体位置与本地锚点较大值、纯音乐占位过滤；当前行与下一行均优先显示译文，无译文时回退原文。
- **译文偏好与组件设置预留**：媒体组件设置键 `widgetSettings.media.lyricsDisplayMode`（实例级 `widgetInstanceSettings.media:<n>.lyricsDisplayMode` 优先）决定行选择：缺省或 `Translated` 时优先译文，`Original` 时优先原文（无对应语言仍回退另一行）。该键已纳入 `BarSettings` 解析，设置页控件留待后续接入。托管模式下由 `MediaControlService.displayPrimaryLyric` / `displayNextLyric` 解析后经 `bar-media` 快照下发，两端显示一致。
- `Controls::mediaView()`：把托管远端快照、本地 MPRIS + 歌词会话、仅歌词会话合成同一 `MediaView`，顶栏媒体胶囊、媒体弹层（`Flyout::music()`）、音乐覆盖层与频谱判定全部经它读取；进度条仍由 `Media` 本地时钟驱动。
- 生命周期：仅独立模式且布局包含 `media` 时创建；配置热改移除媒体组件或切到托管模式时回收子进程；桥接脚本缺失、无 `python3` 或设置 `AFLOAT_NETEASE_WEB_LYRICS_DISABLE=1` 时停用并记录 `lyrics_bridge_unavailable` / `lyrics_bridge`。
- 发布：`native/release.py` 的资源列表加入 `scripts/netease_web_lyrics_bridge.py`，随不可变发布目录携带。

## 验证

隔离 Niri/Xvfb（1280×800，1×）、私有 D-Bus、独立 `HOME`/XDG 目录；临时实验室脚本 `../lab-lyrics/lyrics.py` 启动 `afloat-native --shell`、私有 MPRIS 桩（`lab-cm/mpris.py`，Aurora Lane / Lab Ensemble，锚点 64s）并向桥接 `127.0.0.1:18777/push` 推送同曲 LRC（`[01:02] First line / [01:05] Second line / [01:08] Third line` 与对应译文）。未运行任何自动化测试套件。

```bash
# 构建（worktree）
env CPATH=$(realpath ../../native-launcher/deps/usr/include) \
    PKG_CONFIG_PATH=$(realpath ../../native-launcher/deps/usr/share/pkgconfig) \
    JOBS=4 native/build.sh ../../native-launcher/deps/noctalia ../build-lyrics

# 场景：mpris | webonly | mismatch
env PATH=/usr/bin:/bin:/usr/local/bin:$PATH \
    PYTHONPATH=/home/Sighthesia/.local/lib/python3.14/site-packages \
    AFLOAT_NATIVE=$(realpath ../build-lyrics/build/afloat-native) \
    scripts/isolated-session.sh scripts/isolated-niri-run.sh --command \
    /usr/bin/python3 ../lab-lyrics/lyrics.py mpris ../lab-lyrics/runs/mpris-final
```

## 验收结果

- **顶栏胶囊**：`mpris-final/01-bar-lyric.png` 中胶囊主行显示当前译文「第二句译文」、副行 `Lab Ensemble - Aurora Lane`，高度与无歌词时一致，进度条正常；时间线推进后主行切到「第三句译文」。`webonly-final/01-bar-lyric.png` 中无 MPRIS 时仅凭桥接快照显示同样双行。
- **媒体弹层**：`mpris-final/03-flyout.png` 在传输区与播放器列表下方显示歌词条（当前行 14px SemiBold、下一行 12px secondary、左侧 3px 强调条）；`04-flyout-advanced.png` 推进后仅剩当前行且面板高度收紧。`webonly-final/03-flyout.png` 中无本地播放器时显示只读曲目、来源 `netease-web` 与歌词条。
- **音乐覆盖层**：`mpris-final/02-overlay.png` 显示标题/艺术家/传输控制；`webonly-final/02-overlay.png` 中无播放器时传输按钮禁用，歌词不改变覆盖层几何。
- **不匹配挂起**：`mismatch-1/01-bar-lyric.png` 与 `04-flyout.png` 中 MPRIS 播放 Aurora Lane 而桥接推送 Other Song，顶栏与弹层保持 Aurora Lane 且不出现歌词条。
- **译文偏好**：缺省（`translated-2`）顶栏与弹层显示译文「第一句译文 / 第二句译文」；设置 `widgetInstanceSettings.media:0.lyricsDisplayMode=Original`（`original-1`）后改为原文 `Second line` / `Third line`，证明设置键已生效。
- **托管模式一致**：`managed_lyrics.py lyrics-remote` 以真实 Quick 宿主 + `bar-media:1` 推送同曲译文，`media_remote present=1 playing=1 lyric=1 next=1`，顶栏与弹层均显示译文（`managed-lyrics-4/01-bar.png`、`03-flyout.png`），`check-shell.sh --all` 退出码 0、host rejects=0。
- **进程日志**：`native.log` 依次记录 `lyrics_bridge_start port=18777`、`lyrics_payload title=Aurora Lane playing=1 lyric=1 trans=1 duration=214000`，退出清理无残留子进程。
