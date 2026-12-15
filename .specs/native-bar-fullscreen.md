# M3 · 托管顶栏全屏自动隐藏与边缘唤回

对照 `modules/bar/FullscreenBarLogic.js`、`modules/bar/TopBar.qml`（`_sendReveal`、`revealProbe`、`barSlide`）、`services/FullscreenDetect.js` 与 `services/NiriService.qml`（`fullscreenOutputs`），在独立分支与私有 Niri 中实现托管顶栏的全屏自动隐藏与边缘唤回，不修改日用启动入口。

## 协议与边界

- **按输出隔离**：Native 在 `Bar` 内按输出持有独立的全屏/唤回状态机，不设全局布尔值，直接承接下一包多屏。
- **能力协商**：子进程在托管顶栏 `mounted` 后发送 `bar-fullscreen:1`。未订阅的旧子进程不收到任何 `bar-fullscreen:` 命令；旧宿主忽略该订阅并保持常显回退。
- **宿主快照**：宿主在 `NativeBridge.qml` 合并 `autoHideFullscreen`、`NiriService.fullscreenOutputs` 与每输出 Quick 侧浮层固定态（设置面板、通知中心、经典启动器、确认遮罩、弹窗/提示），以 `bar-fullscreen:<JSON>` 发送：
  `{"enabled":bool,"outputs":{"<connector>":{"fullscreen":bool,"pinned":bool}}}`。超 64 KiB 或非法 JSON 拒绝并回读日志。
- **表面与输入**：
  - 顶栏层位于 `ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY`（与 `TopBar.qml` 一致），确保全屏窗口下边缘探针与唤回后的顶栏位于全屏窗口之上。
  - 收起时保留同一 layer surface 与独占区，仅将内容平移退场（不淡出），在锚定边缘绘制 3px 尖角提示条（不透明度随退场与 160ms 过渡），并将 `wl_surface` 输入区收窄到 3px 边缘条。
  - 仅在 `(width, height, bottom, claimsFullRegion)` 离散变化时提交输入区，不在动画帧内逐帧提交。
  - 动画曲线对齐 Quick：进入 `OutCubic`，退场 `InOutQuad`，时长按剩余距离缩放 `max(100ms, round(240ms * distance))`；减弱动效直接落终态。
- **状态机与防抖**：
  - 全屏进入、禁用自动隐藏、临时让渡（`owned`，独立于 `fullscreen`）、固定态（Native 弹层/启动器或宿主浮层）、指针进入/移动/离开、200ms 兜底空闲隐藏，逐项对齐 `FullscreenBarLogic.js`。
  - 指针已在边缘（距边缘 ≤ 5px）时进入全屏必须撤防（`armed=false`），不得反复唤回或吞入控件点击；指针移出边缘后再重入才重新唤回。
  - 热改高度、上下边、浮动间距后清零旧指针距离并立刻重算输入区，不遗留旧输入区。

## 验收条件

- [x] F1 **能力协商与旧版兼容**：新子进程订阅 `bar-fullscreen:1` 并收到 `ack`；旧版二进制 `1a72bba6` 挂载不订阅且不收到 `bar-fullscreen:` 命令，无 `reject` 或回退异常。
- [x] F2 **窗口判定与工作区**：私有 Niri 中用真实 `kitty` 窗口对照普通窗口、最大化列（不隐藏）、真全屏（隐藏）、切到空工作区（恢复）、切回全屏工作区（隐藏）、退出全屏（恢复）、关闭 `autoHideFullscreen`（全屏下保持显示）；全屏切换前后独占区不释放、无桌面重排。
- [x] F3 **边缘唤回、防反复与输入区**：上栏与下栏均验证边缘进入唤回、栏上停留不闪退、离开立即收起、重入再次唤回；指针已在边缘时进全屏保持收起不反复唤回、移出再进才唤回；输入区仅在离散态变化时提交且收起态点击全屏窗口不泄漏。
- [x] F4 **弹层穿越、启动器、热改与回退**：全屏唤回后悬停打开 Native 弹层并移入弹层保持顶栏不收起，移出弹层后顶栏收起；全屏下打开/关闭 Native 启动器（含设置页）固定并归还顶栏；全屏下点击通知/蓝牙等宿主浮层保持顶栏固定；全屏态热改高度、上下边缘、浮动间距后无旧输入区残留；`native stop` / 未知布局回退 Quick 正常，无双栏。

实拍与状态记录见 [docs/native-launcher/shell/fullscreen.md](../docs/native-launcher/shell/fullscreen.md)。
