# 区域 1 续 · 原生音乐覆盖层（AC-11 音乐覆盖层 / Now Playing）

> **状态**：已实现并验收，证据见 [`docs/native-launcher/shell/music-overlay.md`](../docs/native-launcher/shell/music-overlay.md)（C1–C5 通过，隔离实拍含 Quick 原版同区域对照、1.25× 与旧版 `1a72bba6` 兼容回归）。补齐区域 1 剩余的音乐覆盖层（Quick `OsuMusicOverlay.qml` / `TopBar.qml` `musicWindow`），实现为 native 自己的 340×130 浮动覆盖层表面，与现有 `Flyout::music()` 媒体弹层分工：**点击顶栏媒体胶囊打开/关闭覆盖层；覆盖层 playlist 按钮打开完整媒体弹层；IPC `MediaService media` 仍打开完整媒体弹层**。不包含壁纸取色（另见 `native-wallpaper-color.md`）。

## 1. 对照契约（Quick `OsuMusicOverlay.qml` / `MusicControlButton.qml` / `TopBar.qml` `musicWindow` / `2026-08-14-lazer-music-overlay-design.md`）

| 项目 | Quick 行为 | Native 对应 |
| --- | --- | --- |
| 表面 | 每屏 `PanelWindow`，340×130 固定、透明、`ExclusionMode.Ignore`、锚定顶/底 + 右；`margins` 顶/底 = 栏高 + 4，右 = 状态区宽 + 16；`mask` 在 `openState \|\| openProgress > 0` 时覆盖卡片、关闭后为空 | `MusicOverlay : Surface`（每输出按需创建，`LAYER_OVERLAY`，title `afloat-native-music-overlay`），固定尺寸 340×130，锚定顶/右（栏在上）或底/右（栏在下）；`margin` 顶/底 = `config.margin + config.height + 4`，右 = `config.margin + 12`；`exclusive_zone = -1`；打开/动画期间 `input_region` 为整卡，关闭完成后表面销毁 |
| 背景/封面 | 卡片 `#F0191A20`（Qt ARGB）圆角 4；封面块 `width: 92` 自顶至进度条顶，`LazerTheme.osuButtonActive`（adapt ? mPrimary : `#EB1C60`），居中白色 22 bold `osu!` | 卡片 `Box` 满 340×130、`radius 4`、固定 `#191A20F0`（native RGBA 顺序，等价 Quick `#F0191A20`）；封面 `Box` 0..92 × 0..126，填充 `look.accent`（托管 = 宿主 `settingsAccent`，独立 = 调色板派生 mPrimary / 固定回退），居中 `Label` 22 bold 白 `osu!` |
| 文本 | 列左=封面右、右=卡片右、topMargin 13、spacing 2；标题白 16 bold、宽 = 列宽-28 (=220) 水平居中后左对齐、单行 elide 右；艺术家 `musicMuted` 12 单行 elide；无媒体标题 `Tr.q("media.nothingPlaying")`、艺术家空 | `Label` 16 bold 白 x=106（92+(248-220)/2）y=13、width 220、`setEllipsize` 右；艺术家 `withAlpha(look.muted, .72f)` 12，y = 13 + 标题测高 + 2；无媒体标题 `暂无播放内容`、艺术家空 |
| 控件行 | 水平居中于元数据列（中心 x=216）；底边距进度条 13（底 y=113）；间距 12；顺序 shuffle(30)、previous(30)、play/pause(40 描边圆)、next(30)、playlist(30)；Row 顶部对齐（小按钮顶 y=73，描边块 y=73..113） | 同几何：按钮中心 x = 127/169/216/263/305，小按钮 y=73..103，play 按钮 y=73..113；命中区为各自圆按钮矩形 |
| 按钮视觉 | 圆底 `radius=width/2`；hover `#16FFFFFF`；描边宽：outlined 2、activeFocus 1（其余 0）；描边色 active ? musicGold : white；图标 18（outlined 20），色 active ? musicGold : white；禁用 opacity 0.45；shuffle active 金色；图标列表 `icons/{shuffle,previous,play,pause,next,playlist}.svg` | 同：`Box` 圆底 + `setBorder`；图标 `svg(..., size, tint)`；按钮节点 opacity 0.45 当禁用；hover 白 8.7% 透底；点击/激活 ClickFlash 白 0.6→0 160ms 圆底叠加；HDR 高亮：shuffle 本地 active 用金色（lightScheme ? `#8A7000` : `#FFD000`），画播放/暂停/上一首/下一首/playlist 白 |
| 进度条 | 底部 4px 满宽 `#55000000`（Qt ARGB），内部金色 `width = 340 * clamp(progress,0,1)` | 底部 `Box` 0..340 × 126..130 `#00000055`（native RGBA 顺序，等价 Quick `#55000000`）；填充 `Box` 同 y、宽 `340 * clamp(position/length,0,1)`、金色；进度取本地 MPRIS `Media::Player.position/length`（无长度/无本地播放器为 0）；媒体修订到达时刷新 |
| 能力/禁用 | `canGoPrevious` 决定上一首可用；`canTogglePlayback` 决定播放/暂停（playing 时 canPause，否则 canPlay）；`canGoNext` 决定下一首；禁用可见但不可激活；shuffle/playlist 始终可用 | 与 `Flyout::music()` 同一判定（`Controls::player()` 本地播放器优先，`remoteMedia` 提供显示态）；禁用按钮不进入键盘焦点序列、忽略指针点击 |
| 行为/信号 | shuffle 仅本地切换 `screenScope.shuffleActive`（不持久化、无后端）；上一首/播放暂停/下一首调 `MediaService`；playlist 发 `playlistRequested`（Quick TopBar 未接线）；`closeRequested`（Esc）交协调器关闭 | shuffle 成员状态随表面生命周期（不持久化、不下发 bridge）；pre/play/next 调 `Controls::media->previous()/playPause()/next()`；playlist 关闭覆盖层并打开完整 `Control::Music` 弹层（锚定最近一次媒体胶囊点击 x）；Esc 关闭覆盖层并归还焦点 |
| 打开/关闭动效 | `openProgress` 0→1 时长 160ms（`medium`，`outSoft` bezier），关闭 100ms（`fast`）；`opacity = openProgress`；位移 `y = reducedMotion ? 0 : -4*(1-openProgress)`；关闭完成发 `closed` | `Tween reveal`：打开 `advance(160, reduce)`，关闭 `advance(100, reduce)`（`style.h` 的 quintic ease-out 近似 outSoft）；`opacity = reveal.current`；卡片节点 `y = reduce ? 0 : -4*(1-reveal.current)`；关闭动画到 0 置 `finished`、trace `music_overlay_close` 并销毁表面；`reduce` 时立即到终值 |
| 键盘 | `focusFirstControl()`：shuffle → previous → play → playlist 首个可用；Tab 遍历可用控件；Return/Enter/Space 激活；Esc `closeRequested`；关闭后焦点归还 | 打开时 `KEYBOARD_INTERACTIVITY_EXCLUSIVE`，焦点首选 shuffle（始终可用）；Tab/Right 前进、Left 后退，跳过禁用按钮（到端不环绕），移动时 trace `music_overlay_focus`；Return/KP_Enter/Space 激活当前焦点按钮（禁用忽略）；Esc 关闭并 `NONE` 归还焦点；焦点按钮画 1px 白/金字焦点环，outlined 播放键恒有 2px 描边 |
| 入口/互斥 | 顶栏 `OsuTopBarButton`（点击切换，hover 200ms 两行 tooltip）；与 settings/notifications/wave 经 `OverlayCoordinator` 互斥 | native 顶栏无独立音乐图标，**顶栏媒体胶囊即音乐入口**：左键单击切换覆盖层（打开时关闭媒体弹层/其它弹层）；中键保持播放/暂停；悬停预览媒体弹层在覆盖层存在时抑制；打开覆盖层关闭 `Flyout::music`，打开任意 Flyout 或 launcher/设置面板时 `dismiss()` 关闭覆盖层；`bar` 因覆盖层打开而保持 pinned（`isOpenOn` 计入覆盖层）。`OsuTopBarButton` 的 200ms 两行 tooltip 不复刻：native 胶囊本身已常显标题/艺术家，无额外信息 |

## 2. Native 设计

### 2.1 表面与生命周期（`native/controls.cpp` `MusicOverlay : Surface`）

- `Controls` 新增 `std::unique_ptr<MusicOverlay> overlay;` 与 `showMusicOverlay(wl_output*, float anchorX)` / `closeMusicOverlay(bool immediate)`；`Controls::~Controls()` 先释放 overlay。
- `MusicOverlay::initialize()`：`createWlSurface()`，`zwlr_layer_shell_v1_get_layer_surface(..., ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "afloat-native-music-overlay")`，`set_size(role, 340, 130)`，anchor `TOP|RIGHT` 或 `BOTTOM|RIGHT`（跟 `config.bottom`），`set_exclusive_zone(role, -1)`，`set_margin`：上/下 `bottom ? 0 : config.margin + config.height + 4` / `bottom ? config.margin + config.height + 4 : 0`，右 `config.margin + 12`，左 0；`set_keyboard_interactivity(role, NONE)` 初始；`setInputRegion({})`；`setRunning(true)`。回调 `onConfigure` 记录尺寸/缩放并 `refresh()`；`setScaleChangedCallback` 同样 `refresh()`；`setHoldFirstFrameForPendingContent(false)`。
- `show(anchorX)`：新建表面后 `shuffle=false`（新表面）；`openState=true; interactive=true; closing=false; finished=false; reveal.jump(0); reveal.target(1);` 设置键盘 `EXCLUSIVE`，`setInputRegion(full card)`，`wl_surface_set_input_region(m_surface, nullptr)` + commit；聚焦 `focusIndex = 0`（首个可用控件）；`trace("music_overlay_open", "output=%s bottom=%d", ...)`；`refresh()`。
- `hide()`：`interactive=false; closing=true; openState=false;` 设置键盘 `NONE`、清空输入区（`setInputRegion({})`）；`reveal.target(0)`；`requestUpdate()`；trace `music_overlay_close`。`prepare()` 中 `closing && reveal.current <= 0 && !moving → finished = true`。`Controls::tick()` 看到 `overlay->finished` 时 `overlay.reset(); trace("music_overlay_unmapped", "")`。
- 不逐帧修改 layer/anchor/size/margin；不重建表面除关闭后重开；多输出按 `wl_output*` 唯一（一次一个覆盖层，换输出重建）。

### 2.2 绘制与状态（`rebuild(Renderer&)` / `prepare()`）

- `Look look = host.hostLook.value_or(Look{})`；若 `!host.hostLook`（独立/回退路径未设 look）则 `look.light = host.light`，亮色下补 `wash = lazer::accent`、`halo = lerp(accent,白,.95)`（`!flashGlow` 时 `halo/tickHalo` 透明）；`reduce = look.reduce`。
- 颜色：`cover = look.accent`；`gold = look.light ? hex("#8A7000") : hex("#FFD000")`（`Qt.darker("#FFD000", 1.85)` 近似）；`artistColor = withAlpha(look.muted, .72f)`；标题/图标白固定；卡片底 `hex("#191A20F0")` 固定；轨道 `hex("#00000055")` 固定（native RGBA 顺序，与 Quick 常量 `#F0191A20`/`#55000000` 等价；明暗方案仅影响封面块/金色/艺术家色）。
- 构建：`root.setSize(340,130)`；`card = child<Node>(root)`；背景 `Box`；封面 `Box` + 居中 `osu!`；元数据两 `Label`（`setMaxWidth(220)`、`setEllipsize` 右、`alignText`/`setPosition`）；5 个按钮节点（各自子 `Box` 背景、`Box` 焦点环/border、`Image` 图标、`Box` flash 叠加）；进度条底/填充 `Box`；`progressFill` 指针保存在 `MusicOverlay`，`prepare()` 每帧按当前进度更新宽度与可见性（`place(*progressFill, 0, 126, 340*progress, 4)`），进度变化不重建节点（`Media` 修订会触发 `refresh` 重建以更新标题/图标/能力态；进度每帧读取保持平滑）。
- 图标名：`shuffle.svg / previous.svg / pause.svg / play.svg / next.svg / playlist.svg`（已存在于 `modules/lazerbar/icons`）。
- 按钮状态：`enabled` 按第 1 节；hovered（pointer 在命中区内且未关闭、该按钮 enabled）；focused（`keyboardMode && focusIndex == i`）；active（仅 shuffle 的 `shuffle` 布尔）。`Box::setBorder` 按 Quick 规则；`Image::setForegroundTint(fixedColorSpec(color))` 由 `svg()` 完成；禁用按钮所有子节点（或按钮容器 Node）`setOpacity(.45)`。
- 点击闪光：`flashIndex` / `flashStart`；激活时设置；`prepare()` 中对当前按钮的 `flashBox`（圆角 w/2 白色）`opacity = .6 * (1 - ease(elapsed/160ms))`，归零隐藏；reduced 时仍为 100ms 淡出（Quick `ClickFlash` 在 reduced 下 opacity-only 100ms）。重建时保留 `flashIndex/flashStart` 并重新定位 flashBox。
- 动效推进：`prepare()` 内 `UiPhaseScope(Layout)`。`moving = reveal.advance(closing ? fast : medium, reduce)`（`fast=100`,`medium=160`）；更新 `card->setOpacity(reveal.current)`、`card->setPosition(0, reduce ? 0 : -4*(1-reveal.current))`；更新进度条、hover/focus border、flash；`closing && !moving → finished=true`；`requestRedraw()`；`onFrameCallbackDone()` 在 `moving` 时 `requestUpdate()`。

### 2.3 输入与键盘

- `pointer(const PointerEvent&)`：`!interactive || closing` 直接返回；更新 `px,py`、`keyboardMode=false`；`Leave` 清 hover；`Button` 左键：按下记录 `pressedIndex = hit(px,py)`，抬起时若同一命中且按钮 enabled → `activate(index)`；`Motion` 更新 hover；移动/离开触发 `requestUpdate()`。
- `keyboard(const KeyboardEvent&)`：`!interactive || closing || !e.pressed || e.repeat` 返回；`Escape` → `host.closeMusicOverlay()`（经 Controls → hide）；`Tab`/`Right` → 下一个 enabled；`Left` → 上一个 enabled；`Return/KP_Enter/space` → 激活 `focusIndex`；`keyboardMode = true`；trace `music_overlay_focus index=%d`。
- `activate(i)`：`shuffle` → 切换 `shuffle` 并 trace `music_overlay_action action=shuffle active=<0|1>`；`previous/next/playPause` → `host.media->previous()/next()/playPause()`（仅 enabled），trace `music_overlay_action action=<prev|play|next>`；`playlist` → `host.closeMusicOverlay(); host.openMusicPanel(anchor)`（打开完整媒体弹层），trace `music_overlay_action action=playlist`；播放/暂停图标随 `playing` 状态在下次刷新重建。
- 点击 flash 开始后仍立即执行动作（不延迟）。

### 2.4 `Controls` 集成

- `Controls::click(Control::Music, x, button, output)`：
  - `BTN_MIDDLE` 保持 `media->playPause()`；
  - `BTN_LEFT`：若非空 overlay 且仍在同一输出且打开未 closing → `closeMusicOverlay()`（toggle）；否则 `dismiss(true)` 关 flyout、`showMusicOverlay(output, x)`；
  - 其它键忽略。
- `Controls::command("media")` 改为 `openMusicPanel(output)`：保持 IPC 媒体弹层行为（`show({Control::Music}, width/2, true, output)` 或沿用原 `click` 路径的等效显示），使 `afloat-ipc MediaService media` 兼容；`openMusicPanel(output)` 被 playlist 按钮复用（anchor 用最近一次媒体点击 x，缺省 0）。
- `Controls::hover`：当 `overlay` 存在时把 `Control::Music` 视为 `{}`（抑制悬停预览）；其它不变。
- `Controls::isOpenOn(output)`：`flyout` 或 `overlay` 在该输出上为真（顶栏在覆盖层打开时保持 pinned/revealed）。
- `Controls::dismiss(immediate)`：关闭 overlay（`hide()`，immediate 则直接 `reset()`）；`outputRemoved` 清理对应 overlay。
- `Controls::pointer(e)`：先比对 `overlay->wlSurface()`；`Controls::keyboard(e)`：overlay 存在且未 closing 时优先交 overlay，否则 flyout。
- `Controls::refresh(type)`：`type==None || type==Control::Music` 时同时 `overlay->refresh()`。
- `Controls::tick`：`overlay && overlay->finished` → `overlay.reset(); trace("music_overlay_unmapped", "")`；否则 `overlay->tick()`（保留接口空实现或处理闭包）。
- 日志：仅记录状态/动作名/索引，不输出曲目/艺术家/路径。

### 2.5 独立模式与托管模式

- 两种模式都由 native `Media` 驱动（独立模式本地 MPRIS 线程，托管模式 `Media` + `bar-media:` 远端快照补全）；shuffle 纯本地；无新增桥协议、无新增 QML 改动。

## 3. 验收与门禁

1. 隔离 Niri/Xvfb（1280×800，1× 与 1.25×；暗/亮/reduced 各一轮）私有会话 + 私有 MPRIS 桩实拍并亲自看图：
   - C1 打开/关闭：点击顶栏媒体胶囊打开 340×130 卡片（右上、栏下 4px 间距）；标题/艺术家/封面块 `osu!`/控制行/底部金色进度条布局与 Quick `OsuMusicOverlay.qml` 同源截图对照（Quick 宿主在隔离会话加载原版 `modules/lazerbar` 对照）；再点胶囊或 Esc 关闭（160ms 入场、100ms 退场、-4px 位移、reduced 无位移直接切换）。
   - C2 控件与状态：播放/暂停切换、上一首/下一首、禁用态 0.45 透明度且点击无效、shuffle 金色切换仅本地、进度条随播放推进；无媒体时标题 `暂无播放内容`、控制禁用。
   - C3 键盘/焦点：打开即焦点在 shuffle，Tab/Right/Left 跳过禁用项，Enter/Space 激活，Esc 关闭并归还焦点；焦点环与 outlined 播放键 2px 描边可见；鼠标 hover 圆底与点击闪光可见。
   - C4 互斥：覆盖层打开时媒体悬停预览不弹出；点击其它弹层/打开 launcher/设置面板会关闭覆盖层；覆盖层 playlist 按钮关闭覆盖层并打开完整媒体弹层（原 `media.md` 媒体弹层通过 `MediaService media` IPC 与 playlist 仍可用，无回归）；顶栏在全屏自动隐藏下因覆盖层打开保持 pinned。
   - C5 门禁：`scripts/check-shell.sh --all` 退出码 0；旧版 `1a72bba6` 兼容回归（无新协议，零 reject）；全程隔离会话，不触碰日用入口、`lock-test.qml`、真实配置/硬件/音频；不新增自动化测试。
2. 证据落盘 `docs/native-launcher/shell/music-overlay.{md,txt,png}` 并在 `docs/native-launcher/shell/README.md` 索引。

## 4. 边界与后续

- **未做**：`OsuTopBarButton` 的独立工具条按钮与 200ms 两行 hover tooltip（native 顶栏无该按钮，媒体胶囊已显示标题/艺术家）；封面块保持 Quick 的 `osu!` 色块占位（Quick `OsuMusicOverlay` 无专辑封面 `Image` 绑定）；shuffle 不持久化、不下发 MPRIS；进度条不可拖动（与 Quick 相同）；playlist 打开完整媒体弹层而非独立播放列表浏览器；多屏同时只保留一个覆盖层（按 `wl_output*` 重建）。
