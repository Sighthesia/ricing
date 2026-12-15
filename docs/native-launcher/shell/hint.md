# 托管顶栏窗口提示（Hold-Super Window Hint）验证记录

对应规格：`.specs/native-bar-hint.md`。

## 验证环境与命令

- 隔离 Niri + 私有 D-Bus 会话，通过 `WindowHintTriggerService` 的 `AFLOAT_WINDOW_HINT_TRIGGER_CMD` 注入确定性 `hold` / `key` / `release` 事件，使用真实双 `kitty` 窗口（`Alpha Terminal` / `Beta Editor`）与全屏切换验证。
- 同步运行旧版 `1a72bba6` 二进制回归兼容性，未修改日用启动入口。

## 验收结果

- **H1 能力协商与单显示者**：新子进程 `mounted` 后订阅 `bar-hint:1` 并收到 `ack`（`shell.log` 见 `[native] bar hint subscribed 1`）；Quick `TopBar.qml` 抑制重复 `popupHost` 与双固定；旧版 `1a72bba6` 不订阅 `bar-hint:1`，`check-shell.sh --all` 退出码 `0`。
- **H2 真实窗口提示与焦点切换**：`hold` 后弹出锐角 `Flyout` 提示面板（4px 强调色左轨、键盘图标、`概览 | 工作区 1` 标题、窗口卡片与聚焦高亮），点击未聚焦的 `Alpha Terminal` 卡片后经 `Niri::focusWindow` 成功切换焦点（`focused_before=3` → `focused_after=2`），不抢占键盘独占；`release` 后平滑收起并卸载弹层（见 `hint.txt` `popup_closing` → `popup_unmapped`）。
- **H3 全屏态联动**：全屏态顶栏收起后发送 `hold`，Native 自动固定并唤出顶栏，窗口提示浮于全屏窗口之上；发送 `release` 后提示收起，顶栏自动解除固定并在空闲延迟后重新收起；`scripts/check-shell.sh --all` 退出码 `0`（`no QML errors, no service failures`）。

![托管顶栏窗口提示四态实拍](hint.png)

完整时序追踪见 [`hint.txt`](hint.txt)。
