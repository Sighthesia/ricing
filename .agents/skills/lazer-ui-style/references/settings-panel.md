# 设置面板与顶栏右键菜单细节

对应实现：`native/preferences.cpp`、`native/standalone_prefs.cpp`、`native/controls.cpp`（`Flyout::contextPanel`）、`native/layout_edit.cpp`、`native/feedback.h`、`native/palette.cpp`。

## 五层亮度阶梯

暗色与浅色保持同一单调顺序 `rail < control/search < card < panel < section`：

| 方案 | `rail` | `control` | `card` | `panel` | `section` |
|---|---|---|---|---|---|
| 暗色实测 L* | `8.0` | `8.0` | `8.0` | `10.4` | `17.6` |
| 浅色实测 L* | `83.8` | `92.1` | `93.2` | `95.3` | `97.3` |

- 内容底 `panelBg`：暗色取 `look.surface`；浅色取 `lerpColor(look.railInk, sectionColor, .50f)`（`PreferencesPage::Impl::syncColors()` 与 `RightSidebar` 一致），保留 `railInk < panelBg < section < face` 的清晰层差（浅色不再混入过量纯白）。
- 顶部搜索栏为全宽直角 `look.railInk` 色带，无圆角与内外缩进；分类区块为全宽 `look.section` 直角矩形，以 `sectionGap = 4px` 的 `panelBg` 细间隔划分；行内控件缩进约 `8px`。
- 分类区块表头由 `native/style.h` 共享：`sectionHeaderH = 48`、16px 图标（左缩进 `16`）、`sectionHeaderTitleSize = 16px` SemiBold 标题（`x = 40`），垂直居中。设置面板表头图标复用左侧导航同源 `model.icons`（当前分类 `accent`，其余 `inactive`）；右侧侧边栏分类区块同样全宽贴边、4px 间隔，表头同几何，保留折叠 chevron、拖拽 grip 与右侧摘要，无前导竖条与底部分隔线，正文卡片列保持内缩。

## 行卡片与矩形月牙默认按钮（`native/preferences.cpp`）

- 卡片圆角 `cardRadius = 6px`；默认按钮逻辑宽 `28px`、视觉宽 `34px`（右缘与行对齐，多出 `6px` 伸入卡片下方）。
- z 序低于卡片，由卡片右侧圆角自然裁出内凹月牙；`14px` 图标在可见 `28px` 内居中（`x = cardRadius + 7`）。
- 命中分区 `Part::Reset`（`x > railW + w - 36`）与行 hover 互斥；hover 卡片只做 `baseFill → look.hoverFill` 提亮，`row.cardBorder` 仅跟键盘焦点。
- 偏离默认值时由 `row.revert`（`fast 100ms OutQuint`，受 `look.reduce` 门控）滑出；恢复默认向左滑回至 `revert.current <= 0.001f` 后 `setVisible(false)`。按压缩放 `0.985`。

## 滑条刻度反馈（`lazer::SliderTick` + `lazer::Pulse`）

- 仅离散刻度变化时触发（`value != old.value`），点击/拖动/键盘步进/恢复默认共用同一提交路径。
- 闪烁仅覆在已填充进度条上（`fill->x()/y()/width()/height()`），使用 `click` 档（`wash = 0.3`、`800ms OutQuint`）。
- 轨道以中心缩放 `bumpScale = 1.015f`，`bumpReturn = 220ms OutQuint` 回落 `1.0f`；连滑重启计时但不累加缩放；`look.reduce` 时跳过并 `pulse.cancel()`。
- 控件按钮、顶栏/侧栏图标与菜单确认共用 `lazer::Pulse`；文本框聚焦、清空搜索、关闭和纯焦点移动不叠加点击闪烁。

## 顶栏右键分页菜单（`Flyout::contextPanel` + `layout_edit.cpp`）

- **单表面分页**：根页仅放直接操作，按「栏 / 小组件 / 外壳」三组（分隔线/空隙区隔，无组标题）；展开项（`move`、`widget-settings`、`add-widget`）各占一页，页头独立返回箭头退出。
- **单时钟裁切与滑动**：换页由单一 `slow`（`240ms`）`OutCubic` 时钟驱动（返回取反），裁切高度直接插值 `from + (to - from) * slideProgress`，页头槽位随同一时钟收放；非当前页设 `setVisible(false)`。
- **宿主几何协同**：`Flyout` 在 `tabSwapping` 路径直接采纳插值高度，不叠加第二套高度动画；落定后子页变高直接贴合测量值。
- **实时值与结构分离**：widget 设置页行结构来自声明，当前值实时读自配置状态，避免拖动写配置时重建行丢失指针；布局修改经 `lazer::applyLayoutAction` + `ConfigStore` 原子写入。
- **添加小组件页**：两列「图标 + 名称」紧凑网格。
