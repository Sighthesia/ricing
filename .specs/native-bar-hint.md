# M3 · 托管顶栏窗口提示（Hold-Super Window Hint）

对照 `services/WindowHintService.qml`、`modules/bar/HintTitle.js` 与 `modules/bar/TopBar.qml`（`openWindowHint`），将长按 Super 唤出的工作区/窗口提示弹层交接至 Native `Flyout` 渲染，避免在托管模式下与 Quick `popupHost` 叠加冲突或被全屏窗口遮挡；不修改日用启动入口。

## 协议与边界

- **能力协商**：托管顶栏 `mounted` 后发送 `bar-hint:1`。未订阅的旧版子进程不收到 `bar-hint:`，Quick `TopBar.qml` 保留原提示渲染。
- **单显示者**：当 `NativeBridge.barActive && NativeBridge.barHintRequested` 为真时，`TopBar.qml` 不再打开 Quick `popupHost` 窗口提示，由 `NativeBridge.qml` 通过 `bar-hint:<JSON>` 同步 `held`、`title`（经 `HintTitle.title` 计算）、`summary`、`workspaceIndex`、`bindToken`、当前工作区窗口列表与相邻工作区计数。
- **行为对齐**：
  - 按住 Super 期间保持提示常显，不因指针未悬停而自动收起；切工作区或按下组合键时原地刷新标题与窗口条，不重建表面。
  - 点击窗口卡片直接经 `Niri::focusWindow` 聚焦目标窗口；松开 Super 后平滑退场。
  - 全屏模式下按住 Super 自动固定并唤出目标输出顶栏，窗口提示浮于全屏窗口之上；松开后顶栏归还并收起。

## 验收条件

- [x] H1 **能力协商与单显示者**：新子进程订阅 `bar-hint:1` 并收到 `ack`；Quick 不再重复挂载窗口提示；旧版 `1a72bba6` 不订阅且零报错。
- [x] H2 **真实窗口提示实拍**：私有 Niri 中打开双 `kitty` 窗口，经 `AFLOAT_WINDOW_HINT_TRIGGER_CMD` 发送 `hold` → 展示带标题/快捷键与窗口条的锐角提示弹层 → 点击非聚焦窗口成功切换焦点 → 发送 `release` 平滑退场。
- [x] H3 **全屏态窗口提示联动**：全屏窗口下发送 `hold` 唤出并固定顶栏及提示弹层于全屏窗口之上，发送 `release` 后提示退场且顶栏自动收起；`check-shell.sh --all` 退出码 0。
