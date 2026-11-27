# 悬停交接与退场并行：别串行等待，也别丢弃后续意图后保留加速时钟

## 症状

指针快速划过多个顶部栏悬停弹窗后离开 bar：前面连续切换的菜单都很流畅，唯独最后一个菜单显得很突兀——表现为猛撞到位、静止发呆、再突然抽走，或有时顺滑、有时突兀（取决于离开前是否短暂擦过下一个图标）。

## 根因

两个独立的时钟状态在「快速扫过 → 离开」这一瞬间叠在一起：

1. **串行等待把退场拆成多段割裂动作**：如果关闭路径在 `closeTimer` 之后还依次等待 `contentSlideMotion` 落地、托盘异步 D-Bus 行批量触发的 `heightLagMotion` 收敛、以及额外的静止 dwell，就会在指针早已离开后串出「水平滑入 → 底边慢爬 → 原地发呆 → 向上抽走」四段不同节奏。反之，如果在 `beginExit()` 里强行 `contentSlideMotion.stop()`，又会把两个菜单的接缝冻在卡片中间一起退场。
2. **被丢弃的后续意图把上一跳留在了加速时钟上**：快速扫过时，下一个图标的到达会触发 `BarPopupMotion.shortenedSlide()` 把当前滑入从 `handoffDuration`（320ms OutCubic）压短到 ~90ms。如果指针几毫秒后离开 bar，`cancelPendingHover()` 丢弃了 `pendingIntent`（后面不再有菜单接力），却没有把 `contentSlideMotion` 还原回正常速率——导致最后一跳在 90ms 内猛撞到位，此时 `closeTimer`（100ms）还没到点，形成硬停顿再退场。

## 正确做法

- **滑入与退场并行，不串行等待、也不截停接缝**：`closeTimer` 确认双方 hover 归属都已离开后，直接 `beginExit()` 启动退场 `revealMotion`（600ms InQuad），并**保持 `contentSlideMotion` 和 `heightLagMotion` 继续跑完**。InQuad 退场前 ~120ms 几乎不动，刚好与滑入尾段减速自然衔接成一条弧线，既不卡接缝也不发呆。
- **取消排队意图时还原完整 OutCubic 尾段**：当 `cancelPendingHover()` 丢弃 `pendingIntent` 且 `_slideShortened` 为真、滑入仍在运行时，按 OutCubic 的精确剩余时长 `handoffDuration × ∛(1 - contentSlideProgress)` 恢复 `contentSlideMotion` 并清除 `_slideShortened`。

代码位置：`modules/bar/BarPopupHost.qml`（`tryClose()`、`beginExit()`、`cancelPendingHover()`）。

## 同一个弹窗的第二个入口：指针在展开途中移进面板

顶栏 widget 与它下方的悬停面板是两个表面。指针从 widget 向下移进面板时，**widget 的 leave 比面板的 enter 早 1–3 帧**，所以「离开」并不等于「放弃」。若在 leave 时就启动收回，展开会先倒退再重新开始：隔离实测离开时 `revealProgress` 0.353，16ms 后进入面板时已跌到 0.157（约 20% 的可见倒退），50ms 后进入则跌到 0.003（面板几乎消失并重播整段展开）。

正确做法：中止的展开**原地暂停**而不是倒放——`revealProgress` 冻结在当前值，`_openingPausedForLeave` 置位，由 `closeTimer`（100ms）决定后续：指针落进面板则 `resumeOpeningForHover()` 从冻结帧继续（观感是展开继续），真正离开则 `beginExit()` 从该帧按距离比例收回。closeTimer 的 inside-region 延后分支也要顺带恢复展开，否则指针明明在面板上却会冻住。

诊断口诀：比较「leave 帧的 `revealProgress`」与「enter 帧的 `revealProgress`」，出现下降即为倒退，与退场曲线无关。

## 托盘二级菜单：挂载成本落在动画帧上

「展开途中鼠标扫到带二级菜单的行会卡」实测证据（`scripts/afloat-ipc settings debugHover true`，见下方探针）：4.4 秒内 GUI 线程被阻塞 14 次，其中 6 次正是 `reveal 0.78–0.95` 且 `submenuPhase=opening` 时，单帧阻塞 38/46/59/59/106/122ms。原因是二级菜单首次挂载（另一棵 DBusMenu 子树、行、裁剪、输入区域）是冷路径，被放在了展开动画的帧里。修法是**宿主展开未落地前挂起二级菜单请求**（`BarTrayMenuContent.hostRevealInFlight`），落地后立刻补开。

同一日志里另有 8 次 `reveal=0` 的 78–95ms 阻塞，是主菜单体首次挂载（发生在「等行数据稳定」阶段）——只推迟出现、不卡动画，属另一层可优化项（预热挂载）。

### 判定手法：先证明"到底卡不卡"

录屏不能作为判据：OBS 恒定 60fps 封装，会把重复帧写成正常帧，整帧重复既可能是合成器没出帧，也可能是采集复制，文件里无法区分。可靠做法是在 QML 里加一个**只在 `debugHover` 打开时运行**的 8ms 定时器，仅当它迟到 ≥24ms（说明 GUI 线程被占）才写一行，并带上当时的 `reveal/slide/submenu 进度`、`regionCommits`、`mapChurn`、`heightEndpoint/lag`、`target vs display 尺寸`。该探针用「故意阻塞 GUI 线程 150ms」验证过会记录 `gapMs: 154`。实现见 `modules/bar/BarPopupHost.qml` 的 `frameStall` 探针（临时诊断代码）。

## 已排除的死路

- **只调退场曲线或时长**（把退场改成 `page` 320ms OutCubic）：破坏全壳 `settingsSlide` 600ms InQuad 节奏，观感过快，且治标不治本。
- **增加 `exitDwell` / 等待 `heightLagMotion` 落地再退**：反而拉长离开后的滞留时间，让最后一张卡片在鼠标离开后经历猛撞 → 爬底 → 发呆 → 抽走，观感更突兀。
- **离开时立刻 `contentSlideMotion.stop()` 原地退场**：接缝卡死在卡片中间一起收走，出现半截旧菜单与半截新菜单冻结退场。
- **把孤立的「宽高不同步」当主因**：逐帧审计证实 `displayWidth/Height` 在 handoff 内本就严格等于 `from + (to - from) * contentSlideProgress`（0.0px 偏差）；唯一不同步的只是迟到行批量 `heightLagMotion`，统一其 token/曲线到 `handoffDuration` + OutCubic 是合理清理，但本身不是「最后一张突兀」的根因。

## 验证口径

- 用 60fps 录屏逐帧比对「顺滑样本」与「突兀样本」，并配合 `scripts/afloat-ipc settings debugHover true` 抓真实时间戳（隔离环境的动画时钟比真实墙钟快约 3.4 倍，只能验证状态流转和零跳变，不能替代真机手感时长判断）。
- 隔离验证覆盖两条链路：1）滑入中途离开 → 退场立即并行启动且 `contentSlideProgress` 自然走到 1；2）擦过第三个图标触发 `_slideShortened` 后立即离开 → `_slideShortened` 立刻复位为 `false`，滑入在退场启动后继续平滑落地，表面正常卸载。
