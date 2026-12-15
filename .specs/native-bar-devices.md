# M3/M4 · 托管顶栏设备弹层与右键上下文菜单

对照 `modules/bar/BarPopupActions.qml`、`modules/bar/widgets/{Brightness,Battery,Network,Bluetooth}.qml` 与 `modules/bar/ContextMenuLogic.js`，将 Native 托管顶栏原有的只读通用 `systemPanel` 拆分为与 Quick 视觉/交互对齐的专用设备弹层，并补齐顶栏右键上下文菜单；不修改日用启动入口。

## 协议与边界

- **单写入者与能力协商**：
  - 托管顶栏 `mounted` 后发送 `bar-devices:1`；未订阅的旧版子进程不收到任何 `bar-devices:` 命令。
  - 宿主在 `NativeBridge.qml` 合并并按变化发布 `bar-devices:<JSON>`（上限 64 KiB），只携带显示所需只读快照（亮度、电池与合盖策略、网络链路与 Top 12 热点摘要、蓝牙适配器与 Top 12 设备摘要），绝不传递 Wi-Fi 密码或凭据。
  - 子进程仅发出经宿主校验的意图命令：`brightness-set:<1..100>`、`lid-toggle`、`wifi-toggle`、`wifi-scan`、`wifi-connect:<enc>`、`wifi-disconnect:<enc>`、`bt-scan`、`bt-device:<enc>`、`sidebar:<page>`、`bar-context:<action>:<section>:<index>`；Quick 服务保持唯一配置与系统服务写入者。
- **视觉与动效对齐**：
  - 弹层主体保持 `radius: 0` 直角矩形、左侧 `4px` 强调条标题栏与 `settingsCard` 内卡片（`radius: 6`）；进度条/电量条采用 `radius: 3` 与状态色（充电暖琥珀、低电粉红、正常强调色），选中行采用 `selectedFill` + 尾随对钩。
  - 托盘图标右键保留原有 DBusMenu，不被顶栏上下文菜单劫持。

## 验收条件

- [x] D1 **能力协商与旧版兼容**：新子进程订阅 `bar-devices:1` 并收到 `ack`；旧版 `1a72bba6` 挂载不订阅且不收到 `bar-devices:`，无 `reject` 或报错。
- [x] D2 **亮度弹层与滚轮交互**：悬停亮度打开独立亮度滑条弹层，支持拖动/点击滑条与顶栏滚轮步进，意图经 `NativeBridge` 达 `BrightnessService` 并回读更新；无背光设备时明确展示回退状态。
- [x] D3 **电池与网络专用弹层**：悬停电池展示电量卡片、水平电量条、功率/时长读数与合盖策略行（不可用时显示原因）；悬停网络展示当前链路、Wi-Fi 开关与网络列表，左键可打开侧栏 `battery`/`network` 页。
- [x] D4 **蓝牙悬停弹层**：悬停蓝牙打开专用蓝牙弹层（电源开关、扫描状态、设备列表或不可用提示），左键打开侧栏 `bluetooth` 页，中键切换开关。
- [x] D5 **顶栏右键上下文菜单**：在顶栏组件与空白区右键打开 sharp 上下文菜单（托盘图标右键仍打开托盘菜单）；执行移除/移动组件经 `BarLayoutService` 写回并经 `bar-layout:` 热更新回 Native 顶栏；切换布局编辑模式平滑交回 Quick，退出后恢复 Native 顶栏；`check-shell.sh --all` 零报错。

实拍与事件记录见 [docs/native-launcher/shell/devices.md](../docs/native-launcher/shell/devices.md)。
