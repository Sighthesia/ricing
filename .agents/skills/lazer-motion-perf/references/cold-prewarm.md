# 一次性冷路径预热（Cold-Path Prewarm）

适用症状：**第一次**打开启动器或首次大范围搜索/展开明显卡顿，第二次重复同一操作流畅，且稳态滚动/动画帧率正常。这是冷初始化集中爆发，不是稳态每帧性能问题——先预热冷路径，不要贸然重写搜索或列表架构。

## 判定边界

满足以下全部条件时优先采用预热：

1. 卡顿强集中在**首次**触发；
2. 第二次触发明显流畅；
3. 现有查询与列表结构满足需求，无需破坏既有排序、匹配或键盘行为。

若暖态下每次大查询依然严重掉帧，则不属于冷路径问题，应转向列表/布局热路径分析（见 [surface-resize.md](surface-resize.md)）。

## Afloat Native 中的既有预热链路

不要另起炉灶，先复用并排查现有四条冷路径：

1. **后台 CPU 字体/Pango 上下文预备**（`native/main.cpp` `prepareFonts()` + `native/noctalia-text.patch`）：
   - 当环境变量 `AFLOAT_PREWARM` 未设置或为 `"1"` 且可用 CPU 数 `>= 2` 时，启动阶段起异步线程构造纯 CPU 的 `CairoTextRenderer`（不碰 GL/纹理），把 `launcher::TextPrimer::runs` 全部预测量一遍，随后通过 `RenderContext::initialize(gl, std::move(fonts))` 一次性移交渲染线程绑定 GPU 句柄。
   - 单核环境下跳过异步线程（避免与 EGL 和首帧窗帘争核），退回到主循环空闲切片。
2. **主循环空闲分片字体预热**（`native/launcher_prime.h` `launcher::TextPrimer` + `native/main.cpp`）：
   - `TextPrimer::runs` 覆盖启动器 11 组代表性字体/字号/字重与 `monospace` 分类计数键（标题、副标题、中文/英文、等宽数字）。
   - 在 `idlePrime` 且无待绘制帧时，每次空闲切片通过 `ScaledRenderer` 仅推进 1 条 `primer.step(view)`，覆盖同步回退或最终输出缩放与启动时不一致的情况。
3. **离屏着色器与字形缓存预热**（`afloat-native warm` / `warmRenderer()`）：
   - `TextPrimer` 跑完后调用 `warmRenderer(wayland, renderer, scale, cancelCheck)` 预热渲染管线，并通过 `poll(ipc->fd, ...)` 保证一有打开请求立刻中断让路。
4. **应用索引与图标解析离主线程**（`native/apps.cpp` `AppIndex::refresh()` + `native/panel.cpp`）：
   - GIO `.desktop` 枚举、搜索折叠与图标路径解析在独立工作线程执行，完成后整批发布并通过 `eventfd` 唤醒主 `poll` 循环；偏好设置打开时再按需触发 `FontCatalog`、`PresetCatalog` 与 `PaletteService::requestPreviews()`。

## 通用设计原则

- **只预热小批代表性样本**：字体组合、代表性行/卡片字形与常用图标（如 8–24 项），绝不一次性全量预热整个数据集。
- **不阻塞打开请求，取消即清状态**：
  - 预热必须可中断，且用户发出打开/关闭/切换命令时优先响应真实交互（`main.cpp` 在 `launch()` 打开面板时置 `prewarm = false` 并清除被中断的 `interrupted` 返回态）。
  - 面板框架先就绪，重负载区段延迟或分片就绪；等待期间保留导航与输入，取消请求后确保不会在异步完成后自行弹出。
- **保持真实搜索语义不变**：预热只提前支付冷构建成本（Pango font map、字形纹理、shader、索引快照），不修改匹配规则、排序或焦点逻辑。
- **离屏且不可交互**：任何隐藏预热对象都不能参与命中测试或可见布局。

## 量化验证（冷热对比）

分别测量三个里程碑：**请求返回耗时**、**首帧动效时间**、**可用内容呈现时间**，不要只看总耗时。

- **独立 GPU 对比工具**：使用 `scripts/native-lab/compare.py` 与 `scripts/native-lab/sample.py` 在隔离 Niri 下对比冷/热表现：
  - `AFLOAT_PREWARM=0`（`compare.py --no-prewarm`）测纯冷启动基线；
  - `AFLOAT_PREWARM=1` 测预热后首次打开；
  - `--shell` 测带顶栏常驻场景，`--baseline-native <path>` 对比两个 native 构建版本；
  - 设置 `AFLOAT_PERF_TRACE=1` 记录 `prime_text`（`run=... us=...`）及首开 `tracePolls` 帧日志。
- **验收要点**：
  - 首次打开/首次大搜索明显快于未预热基线，第二次不退化；
  - 取消打开请求后，后台预热或索引完成不会把已取消的面板重新拉起；
  - 预热前后搜索结果、排序与键盘导航完全一致。
