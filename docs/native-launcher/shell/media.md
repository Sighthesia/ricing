# 托管媒体弹层与歌词行验证记录

对应规格：`.specs/native-media-popup.md`（AC-11 常规部分）。

## 验证环境与命令

- 隔离 Niri + 私有 D-Bus + 私有 PipeWire + 隔离 `HOME`；未读取真实播放器、真实 `~/.config/afloat` 或实时桌面会话。
- 私有 MPRIS 桩（`org.mpris.MediaPlayer2.medialab`，外部状态文件驱动）播放私有封面 `cover1.png` / `cover2.png`；NetEase 歌词桥接改到隔离端口 `39165` 并推送本地 LRC 载荷，避免触碰宿主 18765 端口。
- 同步以旧版 `1a72bba6` 验证向后兼容性，未修改日用启动入口。

## 验收结果

- **C1 能力协商与旧版兼容**：新子进程 `mounted` 后订阅 `bar-media:1`（`[native] bar media subscribed 1`），`barMedia` 快照按元数据/封面/歌词变化发布且不逐秒推进度；旧版 `1a72bba6` 不订阅（`bar_media_subscribed=false`）、零报错，`scripts/check-shell.sh --all` 退出码 `0`。
- **C2 顶栏媒体胶囊**：无媒体时胶囊隐藏且不占位；注入播放器后左区显示封面、播放图标与双行歌词（当前歌词行 + `artist - title`），无歌词时回落单行标题。暂停/恢复后图标与进度条同步；通过弹层中心运输按钮点击触发了私有 MPRIS `PlayPause`（`call PlayPause -> playing=True`）；切歌到无 MPRIS `artUrl` 的曲目时由本地缓存封面兜底显示蓝色 `N` 封面而不是空白或上一首封面。
- **C3 媒体弹层**：弹层显示 78×78 封面、标题/艺人/专辑、进度条、运输控件、播放器行与底部歌词条（当前行 14px SemiBold + 下一行 12px secondary + 3px 强调竖条）；无歌词时歌词条高度为 0、面板收为紧凑高度；仅远端歌词会话（`netease-web`、无本地播放器）时展示只读曲目与两行歌词，运输按钮禁用且无进度拖动；等待歌词会话过期后弹层收为紧凑「暂无播放器」且顶栏媒体胶囊消失。
- **C4 整洁与隔离**：全程使用临时 `HOME`、私有 D-Bus、私有端口与临时封面/歌词桥接，未触碰真实播放器、真实历史或宿主机音频设备；`scripts/check-shell.sh --all` 退出码 `0`（`no QML errors, no service failures`）。

![托管媒体弹层四态实拍](media.png)

完整时序追踪见 [`media.txt`](media.txt)。
