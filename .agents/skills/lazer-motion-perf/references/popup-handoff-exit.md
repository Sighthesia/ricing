# 悬停交接与退场并发

覆盖 `native/controls.cpp`（`Flyout`、`Controls::hover`、`Controls::inside`、`Controls::deadline`、`Flyout::show`、`Flyout::hide`、`Flyout::branch`、`Flyout::prepare`）、`native/bar.cpp` 与 `native/tray.cpp` 中顶栏悬停弹窗快速扫过、跨表面移入与托盘二级菜单交互的时序约束。

## 症状

指针快速划过多个顶栏悬停控件后离开顶栏：连续切换时顺滑，唯独最后一个弹窗猛撞停死再抽走，或在重入/二级菜单切换时闪回重置。

## 根因与正确做法

### 1. 退场与在途交接滑入并行，不串行等待、不截停接缝

- **反模式**：关闭时先等 `handoffT` 落地或等异步行高收敛、再加一段静止 dwell，导致离开后拆成“滑入 → 慢爬 → 发呆 → 抽走”四段割裂动作；或关闭瞬间直接停掉 `handoffT`，把新旧面板接缝冻在卡片中间一起退场。
- **正确做法**（`native/controls.cpp` `Flyout::prepare()` / `Flyout::hide()`）：
  - `Controls::inside(false)` 触发 100ms 宽限期 `deadline`；到期确认无悬停目标后调用 `Flyout::hide()`，直接启动退场 `reveal.target(0)`，同时**让在途的 `handoffT`（`page = 320ms`，`OutCubic`）继续把接缝滑完**。
  - 从完全展开态退场使用 `settingsSlide = 600ms` **`InQuad`**（前 ~120ms 几乎不动，与 `OutCubic` 滑入尾段自然衔接成一条弧线）；若在展开尚未完成时放弃（`0.001 < reveal.current < 0.999`），置 `partialRetract = true` 改用 **`OutCubic`** 从当前进度平滑收回，避免 `InQuad` 头部死区。
  - 退场与入场时长均按剩余距离缩放并设下限 `fast = 100ms`：`revDur = std::max(fast, settingsSlide * std::fabs(reveal.to - reveal.from))`。

### 2. 若曾为排队切换压短滑入时钟，取消排队意图时还原精确 OutCubic 剩余时长

快速连扫触发加速交接时，如果指针在下一目标真正接力前就离开顶栏并丢弃排队意图，**不能**把当前滑入留在被压短的加速时钟上（否则最后一跳猛撞到位，再干等关闭计时器）。

- 还原公式：已知当前进度 `p`（`0..1`），`OutCubic`（`1 - (1 - t)^3`）对应的精确剩余时长为 `handoffDuration * std::cbrt(1.f - p)`，按此恢复完整尾段，让最后一跳自然减速融入并行退场。

### 3. 跨表面进入与原地反转（`805e0a7f`、`529aeeef`）

顶栏控件与下方 `Flyout` 是两个独立 `wl_surface`，指针从顶栏向下移入弹窗时，顶栏的 Leave 比弹窗的 Enter 早 1–3 帧：

- **保持悬停弹窗非固定态（`529aeeef`）**：悬停打开始终 `openedAsHover = !pin`（`setPin(false)`），避免吃掉普通悬停关闭路径；离开顶栏后依赖 100ms `deadline` 跨过表面缝隙，指针落入 `Flyout` 即清零 `deadline`。
- **同弹窗退场中重入原地反转（`805e0a7f`）**：`Flyout::show()` 检测到 `owner == c && closing && !finished` 时，**不**重置场景或从 0 重播——直接置 `closing = false`、`partialRetract = false`、`reveal.target(1)`，从当前 `reveal.current` 原地反转展开并保留二级菜单状态，同时记录 `trace("popup_resume", ...)`。
- **未展开到位被放弃时禁止倒退再重播**：若某路径在 leave 瞬间即退场，离开帧与进入帧之间 `reveal.current` 出现下跌即为倒退；应依靠宽限期暂停/保持当前进度，进入后继续展开，真正离开再按距离比例收回。

### 4. 托盘二级菜单：原地反转、桥接走廊与延迟冷挂载（`805e0a7f`）

- **原地反转与防重复重启**：`Flyout::branch()` 在收起途中再次收到空目标时直接返回（`if (collapsing) return`），不按行重启；重入正在收回的同一子菜单时置 `collapsing = false`、`slide.target(1)`，从当前 `slide.current` 原地滑回；转向新分支且已有活动分支时不 `slide.jump(0)`。曲线统一为 `subDur = std::max(fast, 500.f * std::fabs(slide.to - slide.from))`，展开 `OutCubic`、收起 `InOutQuad`。
- **4px 走廊桥接**：主菜单与二级菜单之间的缝隙在 `wl_surface` input region 中补桥，防止指针横向穿过时触发虚假 Wayland Leave。
- **冷挂载避开宿主展开帧**：二级菜单首次解析 DBusMenu 子树与测量文本属冷路径；宿主 `reveal` 仍在行进中时推迟/挂起二级菜单触发，宿主落位后再补开，防止在展开末段（`reveal 0.78–0.95`）制造 40–120ms 主线程卡顿。

## 已排除的死路

- 把退场改成 `page` 320ms `OutCubic` 替代全局 `settingsSlide` 600ms `InQuad`：破坏全壳节奏，观感过快且治标不治本。
- 离开后串行等待 `handoffT` 或异步行高落地再加 dwell：拉长滞留，观感更突兀。
- 离开瞬间强停 `handoffT`：新旧菜单接缝冻在卡片中间一起退场。

## 诊断与验证口径

- **不要拿 60fps 录屏当卡顿判据**：OBS 恒定 60fps 封装会把重复帧写成正常帧，无法区分“主线程卡住未出帧”还是“采集复制”。
- **直接量主循环事件间隔**：读取 `/tmp/afloat-native.log`（或隔离 Niri `shell.log`）的 `mono_us` 与 `popup_open` / `popup_resume` / `popup_closing` / `menu_branch` 事件，必要时临时在 `Flyout::prepare()` 记录相邻帧间隔超过 24ms 的长帧快照（附 `reveal.current`、`handoffT.current`、`slide.current`），验证完删除。
- **隔离验证覆盖三条链路**（`isolated-niri-verify` + `afloat-native-ipc`，注意软件渲染/隔离环境时钟与真机手感时长不同，只用于验证状态流转与零跳变）：
  1. 交接滑入中途离开 → 退场立即并行启动，`handoffT` 继续滑到 1 后清理旧层，表面正常卸载；
  2. 退场途中重入同一控件 → 触发 `popup_resume`，`reveal.current` 单调回升无归零闪跳；
  3. 托盘二级菜单半途收回再重入或切换分支 → `slide.current` 连续原地反转，无 0→1 闪现。
