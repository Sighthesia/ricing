# 托管顶栏视觉与配置对齐验证记录

对应规格：`.specs/native-bar-parity.md`。

## 验证环境与命令

- 隔离 Niri + 私有 D-Bus + 隔离 `brightnessctl` 假桩 + 真实 `tray-dbus-fixture.py`（修复 `Menu.object_path` 与嵌套子项标签解包），运行 `verify_parity.py` 依次验证热切设置、全屏边角、缩放溢出与托盘二级菜单走廊桥。
- 同步以旧版 `1a72bba6` 验证扩展 `bar-layout:` 字段的向后兼容性，未修改日用启动入口。

## 验收结果

- **P1 共享屏幕边角遮罩**：顶栏默认 `screenCornerRadius=16` 非浮动时，顶部左右四角像素为 `[0, 0, 0]` 纯黑平滑圆角；全屏收起顶栏后四角仍保持 `[0, 0, 0]` 与底角对称（对照组旧版 `1a72bba6` 为 `[79, 45, 53]` 直角）；热切 `bar.position="bottom"` 角块即时迁至底栏底角；热切 `bar.floating=true` 后顶栏不绘制角块。
- **P2 组件配置与透明度热同步**：运行中修改私有 `settings.json`（`panelOpacity=0.65`、`clock.timeFormat=HH:mm:ss`、`clock.showDate=false`、`activeWindow.showIcon=false`、`brightness:0.levelReadout="off"`），Native 顶栏原地即时刷新且零重启、零报错。
- **P3 窄屏溢出标记**：`niri msg output winit scale 1.5`（逻辑宽度 `853px`）触发右侧区段裁切，内侧正确绘制 `…` 溢出标记，不与中心工作区重叠。
- **P4 托盘二级菜单走廊桥与旧版兼容**：悬停 `Probe tray A` → 展开 `Network` 左侧二级菜单 → 指针逐步横向穿过 4px 间隙（`628 → 626 → 622 → 480`）高亮 `Connect to lab Wi-Fi`，无误触发 Wayland `Leave`；主/二级弹层退场采用 `240ms InOutQuad`；旧版 `1a72bba6` 正常接受扩展 `bar-layout:` 且 `scripts/check-shell.sh --all` 退出码 `0`。

![托管顶栏视觉与配置对齐六态实拍](parity.png)

完整时序追踪见 [`parity.txt`](parity.txt)。
