---
name: lazer-ui-style
description: "Use when building or styling visible Afloat Native UI surfaces (panels, cards, indicators, icons), working with native/style.h or native/feedback.h tokens, implementing hover/focus rings/click flashes/crescent revert buttons/scroll overscroll, or editing the settings panel, right sidebar, or Flyout/tray submenus (preferences.cpp, right_sidebar*.cpp, controls.cpp)."
---

# Lazer UI 风格与表面规范

Afloat Native 采用 osu!lazer "sharp" 视觉语言：**主体锐利、细节圆润**；时长、缓动与 `reducedMotion()` 统一放在 `native/style.h`（`lazer::`），调色角色、点击闪烁与滑条反馈放在 `native/feedback.h`（`lazer::Look` / `Pulse` / `SliderTick`）。

## 详细参考

| 主题 | 参考文件 |
|---|---|
| 设置面板五层亮度阶梯（暗/浅 L*）、行与月牙默认按钮几何、`lazer::SliderTick`、顶栏右键分页菜单 | [references/settings-panel.md](references/settings-panel.md) |
| `Flyout` 托盘子菜单：遮挡式揭示、退场与中途反向、`level==1` 作用域、4px 走廊桥接、`AboutToShow` 高度保持 | [references/submenu-motion.md](references/submenu-motion.md) |

## 权威实现位置

| 模式 | 源文件 |
|---|---|
| 时长、缓动、`lazer::Tween`、`blendColor`、`reducedMotion()` | `native/style.h` |
| `lazer::Look`、`lazer::Pulse`（SDF `outerShadow` + `Box` wash）、`lazer::SliderTick` | `native/feedback.h` |
| 双速拖尾 `launcher::Trail`、稳定身份入场 `launcher::Arrival` | `native/launcher_motion.h` |
| 壁纸/预设调色板推导、`NativePalette::look()`、`glowFor` | `native/palette.{h,cpp}` |
| 设置页行卡片、月牙默认按钮、边缘接管与橡皮筋滚动 | `native/preferences.cpp`、`native/standalone_prefs.cpp` |
| 6 页右侧边栏、通知卡 `notifRailBg`、可选中行 | `native/right_sidebar*.cpp` |
| `Flyout`、`selectableRow`、`tabTrail`、托盘子菜单、右键菜单、`ToastStack`、`MusicOverlay` | `native/controls.cpp` |
| 顶栏几何、图标比例、跑马灯、工作区拖尾 | `native/bar.cpp` |
| 启动器/剪贴板/快捷键波浪 overlay 与卡片 | `native/panel.cpp`、`native/cards.cpp` |

## 形态层级与圆角

大表面用直角矩形、亮度差和 `4px` 级间距表达层次；圆角用于组件表面、细节和图标。

| 层级 | 圆角 | 对应组件 |
|---|---|---|
| 大表面 | `0` | 面板背景、分类区块（`section`）、侧栏（`rail`）、全屏页、滚动裁切层 |
| 组件表面 | `0–6` | 行卡片（`cardRadius = 6`）、输入框、下拉框、滑条轨道、搜索框、选择胶囊 |
| 交互细节 | `4–6`（约高×0.25） | 滑块 thumb、toggle 滑块、选中高亮块、重置区外角 |
| 图标/徽标 | `≤ 高/2` | 图标容器、状态点 |

- 选中指示：导航/分区表头用细矩形条（侧栏 `4px` 竖条）或菱形色块；可选中列表行用 `look.selectedFill` + 尾随 `check.svg`（`selectableRow`，未选中时槽宽 `fast/OutQuint` 收至 `0`）。
- 顶栏特有还原：顶栏图标按钮带悬停微缩放，ModeSelector 用 `radius = 9` 凹槽胶囊 + 底部锚定 `xScale = 0.97`。其他表面常规按压缩放为 `0.985`，悬停只提亮不缩放。

## 颜色、过渡与焦点

- **常用时长**（`native/style.h` / `feedback.h`）：`instant=70`、`fast=100`、`medium=160`、`slowMs=240`、`scrollMs=300`、`page=320`、`settingsSlide=600`、`clickFlashDuration=800`、`entryFlashDuration=2000`；主缓动 `Ease::OutQuint`。位移/缩放/闪烁响应 `lazer::reducedMotion()`（`look.reduce`）。
- **Hover 与焦点环**：Hover 在 `surface ↔ hoverFill` 间做 `fast`（`100ms`）填充提亮；`1.5px` accent 焦点环仅在键盘导航态（`keyboardMode` / `focusVisible`）显示（特例：开关 hover 显示 accent 边、命名色块 hover 叠 `0.35` 白边）。
- **透明色插值**：`rgba(0,0,0,0)`（`lazer::transparent`）在浅色底上线性插值会产生发灰暗段（实测亮度掉 `0.285`）；透明起点使用目标色 `withAlpha(target, 0.f)`。
- **透明度动画边界**：面板、弹窗、OSD、侧栏及控件主体的出入场与展开/收起**禁止**使用透明度淡入淡出，一律采用完整视口边缘位移动画、尺寸伸缩与 `clipChildren(true)` 纯几何裁切（参照锁屏密码框 `authControl` 与 `OsdOverlay`）。透明度渐变仅限用于**卡片坠落/抛飞退场**（如通知卡 fling、密码点下落）和**列表项/组内切换**（如列表过滤行折叠、组内子项/光标切换）等局部场景。
- **派生 rail 色**：从真实落座表面派生，不跨层借色——面板侧栏 `settingsRail` 压暗 `surface`（`1.15f`），卡片内通知图标条 `notifRailBg` 压暗卡片底色 `cardBg`（`~0.71f`，亮度差 `5.8%`）。

## 闪烁与外发光三档（`lazer::Pulse`）

`lazer::Pulse` 用同一包络驱动内部 `Box` wash 与外部 SDF `RectNode`（`outerShadow`，无 blur pass 延迟）。光晕色经 `glowFor(base, &surfaceColor)` 结合落点底色染色；滑条/进度条只传 `fill` 区域。

| 档位 | 适用场景 | wash 峰值 | 时长 | 缓动 | halo 峰值 |
|---|---|---|---|---|---|
| **click** | 按钮、行、菜单、控件确认 | `0.3` | `800ms`（`clickFlashDuration`） | `OutQuint` | `0.55` |
| **indicator** | 指示条/标记位移动 | `0.3`（浅色 mark `0.55`） | 跟随手势（`Trail` `480ms OutSine`；窗口提示 `320ms InOutQuad`） | 同左 | `0.55` |
| **entry** | 卡片落地、锁屏认证反馈 | `1.0` | `2000ms`（`entryFlashDuration`） | `OutQuart` | `1.0` |

扩散半径 `reach` 分三档：`narrow 5`（细条/频谱；`Trail` mark 用 `6 * 1.25` SDF softness）、`normal 8`（默认 `8 * 1.25`）、`wide 12`（整卡/大事件）。

## 关键组件几何与交互

- **矩形月牙默认按钮**（`native/preferences.cpp`）：逻辑宽 `28px`、视觉宽 `34px`（`28 + cardRadius`），z 序位于行卡片之下，由卡片右侧圆角自然裁出内凹月牙；`14px` 图标居中于可见 `28px`（`cardRadius + 7`）。独立命中区（`Part::Reset`），与行 hover 分区互斥。
- **命名色板条**：`22px` 方块、`4px` 圆角、无文字标签；选中用底部 `accent` 滑条（`fast/OutQuint`）；「跟随主题」画为空心描边（`hollow`）；数据为 `{ value, color, hollow? }`。
- **二级菜单叶子项退场**（`Flyout::leafDismissPending`）：点击 `level > 0` 项先 `branch(-1, 0)` 收完子菜单至 `slide.current == 0`，再 `host.dismiss()`（`level == 0` 或 `reduce` 时直接关闭）。
- **通用滚动物理**（`native/preferences.cpp`）：距顶/底 `80px` 边缘区走 `80ms` 短追逐；越界橡皮筋阻力 `delta * (1 - clamp(stretch / 88, 0, 1))`（最大 `88px`）；停顿 `80–140ms` 后 `260ms` 回弹，回程中收到输入从 `scroll.current` 重算；波浪入场期间暂停滚动，`reducedMotion()` 时直接 clamp。
- **列表与过滤动画**：布局根与视觉裁切子容器分离，间距折入有效高度；柔和折叠行保持对象稳定，用 `reveal` `Tween` 同步缩高与淡出至 `height ≤ 0.5 && opacity ≤ 0.01` 后 `setVisible(false)`。
- **波浪 Overlay Chrome**（`native/panel.cpp`）：默认 `rail`（标题条 + 可折叠 `170↔70px` 竖栏 + 内容列）；另有 `blocks`（三段式横向标签）。色阶与设置面板相反：`headerFill` 最深、分区条居中、`surface` 最浅，无分隔线；页面条无分段时高度为 `0`。
