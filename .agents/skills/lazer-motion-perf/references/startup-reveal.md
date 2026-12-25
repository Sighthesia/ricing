# 启动阶段调度与 Wallpaper Reveal

Afloat Native 启动是一条多阶段流水线：Wayland/EGL 初始化 → 壁纸解码与启动展开 → 顶栏/控件就绪 → 配色提取与预热 → 锁屏交接。现象常表现为“壁纸开屏掉帧”或“顶栏迟到/闪现”，但根因几乎总是冷初始化任务与前几帧动画撞车，或阶段门控（gate）信号失真。

## 1. 先打点看事件循环空洞，再动代码

不要靠猜调动画参数。读取 `native/main.cpp` 与各子系统输出的 `trace()` 日志（`mono_us=<微秒> event=<事件名> ...`，实时会话位于 `/tmp/afloat-native.log`，锁屏守护进程位于 `$XDG_RUNTIME_DIR/afloat-native-lock.log`）：

- 记录每个阶段门控的时间戳（`ready`、`wallpaper_start`、`wallpaper_reveal_start`、`wallpaper_reveal_done`、`bar_state`、`palette_*`）。
- **重点找百毫秒级的 `mono_us` 间隔（event-loop gap）**：主 `poll` 循环出现明显停顿，意味着有同步 CPU/I/O 任务落在了主线程上；紧挨该空洞前后的日志事件往往直接点名罪魁祸首。

## 2. 门控只认真实完成信号，不认空默认值或猜测延时

- **空值不是终态**：配置刚启动时路径为空或异步纹理尚未就绪，绝不能把“空”当成启动完成，否则顶栏会立刻提前落位，等真实壁纸晚到后再触发二次切换撞车。
- **等待真实像素就绪**：`native/wallpaper.cpp` 的 `WallpaperSurface` 在 `beginWallpaper()` 中置位 `revealWaitingForImage` / `bootRevealWaitingForImage`，只有异步纹理真正解码成功（`slots[incomingSlot].texture.valid()`）触发 `handleIncomingResolved()` 时才调用 `startRevealAnimation()`；失败走 `handleIncomingFailed()` 降级，绝不用固定毫秒延时去“赌”图片已解码。

## 3. 独立阶段从“开始信号”并行，不串行等“完成信号”

把顶栏、Niri/设备状态、应用索引全串在壁纸展开完成之后，会白白拖慢桌面可交互时间。

- `native/main.cpp` 在启动时立即并发发起 `AppIndex::refresh(shell)`、`prepareFonts()` 后台 Pango 预备、以及 Niri/设备初始快照收集；用有界窗口 `barDeadline`（100ms）合并首轮快照，若此时已有启动器打开请求在途（`panel && !panel->settled()`），优先让路给交互帧。
- **前提**：并行工作必须真正独立且不重入同一对象图构造；跨线程结果一律通过 `eventfd`/队列在主循环边界消费。

## 4. 首帧禁忌：冷 CPU 任务全部移出帧 1 与主线程

| 分类 | 典型任务 | 规则 |
|---|---|---|
| 必须阻塞首帧 | Wayland 连接、EGL/RenderContext 初始化、壁纸表面创建 | 主路径执行，按真实就绪信号放行 |
| 可并行交叠 | `AppIndex` 扫描、`prepareFonts()`、首轮 Niri/设备快照 | 启动即发往工作线程，主循环边界收敛 |
| 严禁阻塞帧 1 | 配色提取（`PaletteService` 调 `template-processor.py`，~1.6s CPU）、`FontCatalog`（`fc-list`）、`PresetCatalog`、`warmRenderer()` | 全部放工作线程或延迟到空载/按需触发；配色在启动初期可先消费缓存，提取完再通过 `eventfd` 异步更新 |

## 5. 长柔和开屏本身是负荷分摊；启动与手动换壁纸分轨

`native/wallpaper.cpp` 刻意区分两条曲线与时长：

- **启动展开（boot reveal）**：`kBootRevealMs = 3000.f`，曲线 **`InQuad`**（`t * t`）。3 秒缓启加速展开既给开屏足够视觉张力，也自然掩盖底层冷初始化的收尾工作，不额外耗帧。
- **用户切换壁纸（swap）**：`kSwapMs = 480.f`，曲线 **`OutCubic`**（`1 - (1 - t)^3`），保证手动切壁纸干脆利落，不拖沓。

切忌把两条路径合并成同一时长或把 `InQuad` 改成对称慢收尾。

## 6. 锁屏交接与预算重核

- **锁屏 `standby_clear` 门控**（`native/main.cpp` + `native/fullscreen_reveal.h` + `native/lock_client.h`）：锁屏激活前，顶栏进入 `setStanddown(true)`（`standdownMs = 150.f` 快速收起），主循环检查 `(!panel || panel->finished)`、`(!lockReflowActive || micros() >= lockReflowUntil)`（400ms 桌面回流窗口）及每个顶栏 `bar->standdownCleared()` 全部满足后，才向独立进程 `afloat-native-lock` 发送 `standby_clear`。
- **预算联动规则**：一旦拉长任何启动、展开或回流阶段时长，必须全局 grep 检查所有按旧时长校准的 deadline / watchdog（如 `barDeadline`、`lockReflowUntil`），显式同步放宽，否则健康启动会误触发提前放行或降级路径。

## 验证口径

1. 在隔离 Niri（`isolated-niri-verify`）或干净重启后的实时日志 `/tmp/afloat-native.log` 中，核对 `mono_us` 差值确认大空洞已消除而非转移。
2. 遵循 `AGENTS.md` 与 `native-platform-traps`：绝不在已有实例上再起第二个 `afloat-native --shell`；重启前动态获取当前 `NIRI_SOCKET`，重启后确认 `event=bar_state connected=1` 且 `niri msg -j layers` 中壁纸与顶栏表面均已正确映射。
3. 核对锁屏交接时，先确认 `afloat-native-lock --is-locked` 状态，绝不对锁屏守护进程使用 `pkill -9`。
