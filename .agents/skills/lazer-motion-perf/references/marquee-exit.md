# Marquee 退出帧、打断升级与零漂移定位

覆盖 `native/bar.cpp`（`BarScene::MarqueeState`、`SweepMode`、`GlyphRole`、`marqueeOffset`、`mountMarquee`、`interruptMarqueeSweep`、`buildMarqueeSweep`、`sampleMarqueeGlyphs`、`mountMarqueeSweepNodes`、`advanceMarqueeSweep`、`finalizeMarquee`）在长标题滚动、切换、连切打断与槽位收窄时的全部物理约束。

## 六条基础物理法则

1. **按可见视窗扫描全串，绝不切片前缀**：深度滚动后，可见文字远超开头几十个字符。`buildMarqueeSweep()` 遍历整个 `prevText`，只把落在可见视窗 `[scrollX, scrollX + viewRight]` 内的字形生成鬼影，且只对可见鬼影计入 `maxChars`（96）上限；否则长标题滚动后切换会直接凭空消失。
2. **打断时绝不闪现未揭示的新标题**：扫描进入途中再次切换时，只让已显示的字形退场，未揭示的字形直接跳过，不能把完整 `oldText` 瞬间点亮再下落。
3. **防止静止鬼影叠影**：连续打断时，沿用并升级当前存活鬼影（过滤 `curOp <= 0.01f`），在同一 `x` 上不重复生成第二套鬼影。
4. **工作区切换 120ms 桌面合并（desktop hold）**：切工作区常产生瞬时 `window → desktop → next window` 抖动。进入桌面态时保持 120ms hold 暂存前窗标题；120ms 内到达新窗口则取消 hold 直接从前窗过渡到新窗，既不闪现桌面标题也不抹掉正在下落的旧窗鬼影。
5. **恒定线性滚动速度，无时长上限**：`marqueeOffset()` 使用 `marqueeHold`（`native/style.h` 中 `1400ms`）与 `leg = std::max(2000.f, m.overflow * 18.f)`，**严禁设置最大时长上限**（例如 6400px 溢出必须跑满 `115200ms`），避免超长标题突然加速。
6. **扫描交接零水平/垂直漂移**：单行 `Label` 与逐字扫描节点必须共享完全一致的字体族、字重、基线模式与字形水平位置，交接回主 `m.label` 时零跳动。

## Native 已验证的四项关键实现（勿回退）

### 1. 独立 `ghostHost` + `prevSlotW`：槽位收窄时持续遮蔽尾字（`fba06abd`）

长标题切短标题时，顶栏槽位变窄、右侧 `media` 胶囊向左滑动。若把旧字鬼影放在新槽宽 `m.clip` 里，超出新宽度的旧字会在第 0 帧直接被硬裁消失。

- 在 `mountMarquee()` 中给鬼影创建独立兄弟容器 `ghostHost`，左边界钉在 `baseX`（保护左侧图标不被覆盖），宽度取 `std::max(slotW, m.ghostSpan)`，敞开右侧；外层槽位裁剪容器 `sm->clip`（开启 `clipElastic && (mx || mw || slotHasSweep(sm->key))`）随着 `media` 左移平滑扫过并自然遮蔽缩短后的旧字尾部。
- `buildMarqueeSweep()` 计算视窗与最大滚动量必须用上一帧槽宽：`oldSlotW = m.prevSlotW > 0.f ? m.prevSlotW : slotW`，`viewRight = std::min(oldW, oldSlotW)`，`maxScroll = std::max(0.f, oldW - viewRight)`。

### 2. 三态 `SweepMode` 与实时逐字采样打断（`fba06abd`）

`sampleMarqueeGlyphs()` 在每次打断与每帧推进时实时算出每个鬼影与入场字的 `curY` / `curOp`、`anyEnterVisible` 和 `allEntersComplete`：

| 场景 | 状态流转 | 行为与时长 |
|---|---|---|
| 正常切换或前次已全部入场（`allEntersComplete`） | `SweepMode::Scan` | `kScanSweepMs = 480ms` 扫落 + `kGhostFallMs = 200ms` `InQuad` 下落；新字延迟 `kScanGapMs = 260ms` 后以 `kScanRevealMs = 140ms` 扫入 |
| 目标尚未渲染就再次变更（`m.pendingSweep`） | 保持原模式 | 直接覆写 `m.text`，不闪现中间标题也不丢失旧鬼影 |
| 扫入中首次打断，且已有入场字可见（`anyEnterVisible`） | `SweepMode::FastEnterThenExit` | 旧鬼影转 `FastExitOnly` 立刻下落；当前入场字转 `FastEnterExit`，用 `kFastEnterMs = 100ms`（`OutQuad`）快速补全，再用 `kFastExitMs = 140ms`（`InQuad`）整行下落淡出；下一标题延迟 `240ms` 后进入 |
| 仍在初始空白间隔（`!anyEnterVisible`）或 `FastEnterThenExit` 被二次打断 | `SweepMode::FastExit` | 跳过闪现中间标题，仅保留 `curOp > 0.01f` 的在场鬼影以 `kFastExitNowMs = 100ms` 立即加速下落淡出（已在 `FastExit` 时置 `keepSweepClock = true` 不重置时钟） |

### 3. Pango 光标停靠点 + 先 `measure()` 再定位（`d981b45c`、`c456dae2`）

- 逐字扫描节点必须由整串一次调用 `cr.measureTextCursorStops()` 获取精确浮点 `x0` / `x1`，与主 `m.label` 的 Pango 整形和字距完全一致，消除逐字测量 `ceil()` 累积导致的水平漂移与交接抖动。
- `m.label` 与每个扫描字形都设置 `LabelBaselineMode::TextFixedHeight`（锁定行高与基线，防回退字体引起上下跳动），且 `mountMarqueeSweepNodes()` 在 `setPosition()` 前**必须先调用 `gl->measure(cr)`** 初始化 Noctalia 内部 `m_baselineOffset`，否则字形基线会直接画在 `m.baseY` 上（偏高 ~13px）。

### 4. 运动中禁止逻辑坐标取整（`4b482905`）

`m.label->setPosition(-off, m.baseY)` 与 `g.node->setPosition(g.x, m.baseY + g.curY)` 直接传浮点坐标，绝不套 `std::round()`，避免分数缩放下的物理像素跳步（详见 [surface-resize.md](surface-resize.md)）。

## 验证要点

- **深度滚动退出**：超长标题滚出 >1000px 后切短标题，旧字必须在当前可见区完整下落，右侧长尾随 `media` 槽位左移平滑被遮蔽，第 0 帧无硬切、左图标区无溢出。
- **连切打断**：在扫描入场未完时快速连续切 2–3 个标题，验证首次打断平滑快速收尾、空白间隔或二次打断不闪现中间标题、无鬼影残留或叠影。
- **交接与基线**：扫描结束切回 `m.label` 瞬间，文字在水平与垂直方向均 0px 跳动；分数缩放下匀速滚动无步进感。
- **速度线性**：核对 `marqueeOffset()` 对长溢出保持 `overflow * 18ms` 线性关系且不越界。
