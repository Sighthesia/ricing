# M3 · 托管顶栏视觉与配置对齐（圆角遮罩、组件配置热同步、溢出标记、托盘子菜单桥）

对照 `modules/bar/TopBar.qml`（`ScreenCornerMask`）、`modules/bar/BarOverflowMark.qml`、`modules/bar/widgets/{Clock,ActiveWindow,Battery,Brightness}.qml` 与 `.agents/skills/lazer-ui-style/references/submenu-motion.md`，补齐托管顶栏在视觉细节、组件配置热改、窄屏溢出与托盘子菜单穿越上的对齐项；不修改日用启动入口。

## 协议与边界

- **向后兼容的 `bar-layout:` 扩展字段**：保持纯 ASCII 载荷与旧版 `1a72bba6` 兼容（原有 `height`、`bottom`、`margin`、`sections` 不变），新增可选字段：`floating`、`cornerRadius`、`opacity`、`seconds`、`showDate`、`showActiveIcon`、`activeMaxWidth`、`showBatteryState`、`brightnessReadout`；独立模式同步由 `BarSettings::project()` 从 `ConfigSnapshot` 读取。
- **共享屏幕边角遮罩（Bezel）**：与 `ScreenCornerMask.js` (`barCornerMask`) 严格一致——非浮动顶栏绘制顶左/顶右两枚纯黑抗锯齿角块，非浮动底栏绘制底左/底右两枚，浮动或 `cornerRadius <= 0` 不绘制。角块挂在 `BarScene::root`（`content` 之后、非随滑移条移动），全屏收起时角块仍留在屏幕物理四角，半径按输出逻辑短边的一半夹紧而非按顶栏高度夹紧。
- **溢出标记**：当左/中/右任一区因宽度不足省略组件时，在对应区边缘渲染 `…` 标记（对齐 `BarOverflowMark.qml`）。
- **托盘子菜单走廊桥与退场曲线**：`Flyout` 展开二级菜单时将主面板与子面板间 4px 间隙并入 `wl_surface` 输入区，防止指针穿越触发 Wayland `Leave`；主/二级弹层退场采用 `InOutQuad` (`240ms`)。

## 验收条件

- [x] P1 **共享屏幕边角遮罩**：顶栏默认 `cornerRadius=16` 非浮动时，屏幕顶部四角呈现平滑纯黑圆角且全屏收起时仍保留圆角；切换 `bar.floating=true` 或 `screenCornerRadius=0` 后角块即时消失；切换 `bar.position="bottom"` 时角块移至底栏底角。
- [x] P2 **组件配置与透明度热同步**：运行中修改 `panelOpacity`、`clock`（秒/日期）、`active-window`（图标/最大宽度）和 `brightness` 读数模式后，Native 顶栏原地热更新且零重启、零 QML 报错。
- [x] P3 **窄屏溢出标记**：在窄输出或堆叠多组件触发区段裁切时显示 `…` 溢出标记，不与中心区重叠。
- [x] P4 **托盘二级菜单走廊桥与旧版兼容**：在隔离 Niri 中验证托盘二级菜单展开后指针横向穿越 4px 间隙不误触发退场，平滑关闭；旧版 `1a72bba6` 对扩展 `bar-layout:` 字段兼容且 `scripts/check-shell.sh --all` 退出码 0。
