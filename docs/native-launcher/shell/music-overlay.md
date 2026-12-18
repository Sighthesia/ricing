# 原生音乐覆盖层验证记录

对应规格：[`.specs/native-music-overlay.md`](../../../.specs/native-music-overlay.md)（AC-11 音乐覆盖层 / Now Playing）。

## 验证环境与命令

- 隔离 Niri/Xvfb（1280×800，1×；`AFLOAT_LAB_SCALE=1.25` 时逻辑 1024×640、物理 1280×800）、私有 D-Bus、完全隔离的 `HOME`/XDG 目录；不触碰宿主机硬件/音频、真实 `~/.config/afloat/*`、日用启动入口（`qs -c afloat`、`binds.kdl`、`misc.kdl`、`Afloat/Native/mode`）。
- 临时实验室脚本 `../lab-cm/`（未入库）：`mpris.py` 在私有总线提供 `org.mpris.MediaPlayer2.lab`（Aurora Lane / Lab Ensemble，切歌为 Paper Moons，可暂停与推进 Position，记录每次 `PlayPause/Next/Previous` 调用）；`standalone.py` 启动 `afloat-native --shell`，用 `xdotool`（Xvfb 指针/按键）点击顶栏媒体胶囊并操作覆盖层，`grim` 截屏；`managed.py` 经真实 Quick 宿主（`qs -c afloat` + `AFLOAT_NATIVE_MODE=desktop`）托管新二进制并用 `bar-media:` 远端媒体驱动覆盖层；`sheet.py` 拼图。
- Quick 原版对照：在隔离会话以 `qs -p quick-overlay.qml` 加载原版 `modules/lazerbar/OsuMusicOverlay.qml` 与 `MusicControlButton.qml`（同一 340×130 卡片、同一组 `LazerTheme` 默认色），在相同 1280×800 截图后按同一 340×130 区域裁剪对照。
- 全程未新增或运行任何自动化测试套件。

```bash
# 构建
cd source && source ../env.sh && meson compile -C ../neon-build/build -j 2

# 独立 --shell + 私有 MPRIS 桩（每个场景新目录；1.25× 前加 AFLOAT_LAB_SCALE=1.25）
env PATH=/usr/bin:/bin:/usr/local/bin:$PATH \
  PYTHONPATH=/home/Sighthesia/.local/lib/python3.14/site-packages \
  AFLOAT_NATIVE=$(realpath ../neon-build/build/afloat-native) \
  scripts/isolated-session.sh scripts/isolated-niri-run.sh --command \
  /usr/bin/python3 ../lab-cm/standalone.py <music-dark|music-light|music-reduced|music-125|music-nomedia> <out>

# 托管真实 Quick 宿主
env PATH=/usr/bin:/bin:/usr/local/bin:$PATH \
  PYTHONPATH=/home/Sighthesia/.local/lib/python3.14/site-packages \
  AFLOAT_NATIVE=$(realpath ../neon-build/build/afloat-native) \
  scripts/isolated-session.sh scripts/isolated-niri-run.sh --command \
  /usr/bin/python3 ../lab-cm/managed.py music-remote <out>
```

## 验收结果

- **C1 打开/关闭与几何**：`--shell` 暗色 1280×800（栏高 48、边距 0）下点击媒体胶囊 → `music_overlay_open bottom=0 can_prev=1 can_play=1 can_next=1`、`music_overlay_configure width=340 height=130 scale=1.000`；截图中卡片位于 x=928..1268、y=52..182（栏下 4px、右 12px），92×126 封面块居中白色 22 bold `osu!`、标题 16 bold 白、艺术家 12 灰、5 个按钮（中心 x=127/169/216/263/305，播放键 40px 2px 白描边）、底部 4px 金色进度填充（Aurora Lane 播放进度约 40%）。与 Quick 原版同区域裁剪对照：布局、圆角、描边、进度条位置一致；封面块颜色随配色（Native 为壁纸/宿主派生 accent，Quick 对照为默认 `#EB1C60` 固定色），文字与按钮一致。再次点击媒体胶囊触发 `music_overlay_close` → `music_overlay_unmapped`（160ms 入场、100ms 退场）；Esc 同样关闭并归还焦点（`music_overlay_close`/`unmapped`）。`AFLOAT_REDUCED_MOTION=1` 时打开即到位、无位移；亮色主题卡片仍为固定深色底 `#191A20F0`，封面取亮色调色板 accent，金色切换为 `#8A7000`（进度/激活），艺术家色可读。1.25× 下 `bar_configure width=1024 height=48 scale=1.250`、`music_overlay_configure width=340 height=130 scale=1.250`，物理 425×162 卡片与栏下 4 逻辑 px/右 12 逻辑 px 间距一致，文字清晰无裁切。
- **C2 控件与状态**：播放/暂停按钮点击 → `action=playpause`、`media_state playing=0`、私有 MPRIS 记录 `call PlayPause -> paused`，图标由暂停变为播放三角（描边圆保留）；再点恢复 `playing=1`。下一首 → `action=next`、MPRIS `call Next track=2 title=Paper Moons`，标题变为 Paper Moons、进度回零（截图核对）；上一首 → `action=previous`、`call Previous track=1 title=Aurora Lane`。shuffle 点击 → `action=shuffle active=1`，按钮图标与描边变金色，其它按钮保持白色；未调用任何 MPRIS/宿主后端（仅本地状态）。无媒体场景（`music-nomedia2`，覆盖层打开期间停止 MPRIS 桩，`media_state players=0`）：标题 `暂无播放内容`、艺术家空、上一首/播放/下一首暗淡至 0.45 透明度且不可点，shuffle 与 playlist 仍亮；有媒体时进度填充随播放位置推进（本地 MPRIS Position 每秒推进）。
- **C3 键盘/焦点**：打开后 `focusFirstControl` 在 shuffle（首个可用）；`Right`/`Tab` → `music_overlay_focus index=1`（previous），画面显示 1px 白焦环；继续 `Right` → `index=2`（play）；`Left`/`Tab` 反向；`Return`/`Space` 激活当前焦点（`action=playpause`）；`Esc` 关闭（`close` → `unmapped`）。鼠标悬停 previous 显示圆底 hover 填充；点击 play 命中帧出现白色 0.6→0 圆形闪光（放大对照）且动作立即生效。1.25× 与亮色下焦点环/描边/闪光同样可见。
- **C4 互斥与入口**：覆盖层打开时鼠标悬停媒体胶囊不弹出悬停预览（`hover` 抑制）；点击音量图标/打开其它弹层触发 `music_overlay_close` → `popup_open type=7 pinned=1 anchor=393` → `music_overlay_unmapped`（先关覆盖层再开弹层）；覆盖层内点击 playlist → `action=playlist`、`music_overlay_close`、`popup_open type=7 pinned=1 anchor=393`（完整媒体弹层，锚定媒体胶囊 x），`music_overlay_unmapped`，画面显示原媒体弹层完整内容（封面/标题/运输/进度/歌词行）无回归；再次点击媒体胶囊关闭覆盖层；`MediaService media` IPC 仍打开完整媒体弹层（`managed.py` 与既有 `media.md` 覆盖）。托管模式（`music-remote`）下真实宿主 `media_remote present=1 playing=1` → `music_overlay_open ... can_prev=1 can_play=1 can_next=1`，点击播放/下一首触发 `action=playpause`/`action=next` 并回写宿主 `media_remote` 状态变化，宿主 `[native] palette subscribed 1` 与 `palette_host` 同步；覆盖层存在时顶栏因 `isOpenOn` 保持 pinned（全屏自动隐藏路径沿用既有 `bar-fullscreen` 逻辑，独立/托管均无额外表面）。`music_overlay_open` 后换输出/弹层打开时覆盖层销毁（`outputRemoved`/`dismiss`）。
- **C5 门禁与兼容**：`meson compile -C ../neon-build/build -j 2` 退出码 0；真实 Quick 宿主（新二进制）会话内 `scripts/check-shell.sh --all` 退出码 **0**（`no QML errors, no service failures`）；旧版 `1a72bba6` 兼容回归同一宿主下正常挂载、`reject` 计数 0、`scripts/check-shell.sh --all` 退出码 **0**。本次未新增桥命令：仅扩展现有 `bar-media:` JSON 的可选字段 `canGoPrevious/canTogglePlayback/canGoNext`，旧宿主缺省时远端媒体按钮禁用（无 `capsKnown`），本地 MPRIS 不受影响；无新增 QML 组件声明，`native-inventory` 未变。
- **边界**：不复刻 `OsuTopBarButton` 与 200ms 两行 tooltip（native 媒体胶囊常显标题/艺术家）；封面为 `osu!` 色块占位；shuffle 不持久化、不下发后端；覆盖层不提供独立播放列表浏览器，playlist 交完整媒体弹层；同一时刻只保留一个输出上的覆盖层。完整时序与日志摘录见 [`music-overlay.txt`](music-overlay.txt)。

![音乐覆盖层：暗/亮与 Quick 原版对照、控件状态、无媒体、键盘焦点、点击闪光、playlist 弹层与关闭](music-overlay.png)

上三行：Native 暗色（wallB 派生配色）与 Quick 原版同区域对照、Native 亮色；shuffle 金色本地激活、播放/暂停暂停态、下一首；无媒体禁用态、键盘焦点 previous 焦点环、play 点击闪光放大。底部：playlist 打开完整媒体弹层（先关覆盖层，锚定胶囊 x）与再次点击胶囊/Esc 关闭后桌面。
