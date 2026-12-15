# 托管通知中心与 Toast 弹窗交接验证记录

对应规格：`.specs/native-notices-ui.md`（AC-10 通知 UI 阶段）。

## 验证环境与命令

- 隔离 Niri + 私有 D-Bus 会话，通过真实 `org.freedesktop.Notifications.Notify` 发送普通通知与带动作按钮（`Inspect` / `Silence`）的紧急通知；Quick `NotificationService` 保留唯一 D-Bus 拥有者与历史写入权。
- 同步运行旧版 `1a72bba6` 对照兼容性，以及 `native stop` 回退演练，未修改日用启动入口。

## 验收结果

- **N1 能力协商与单显示者**：新子进程 `mounted` 后订阅 `bar-notices:1` 并收到 `ack`；Quick `NotificationHost` 隐藏并释放输入遮罩，无双份弹窗；旧版 `1a72bba6` 不订阅且由 Quick 正常绘制 Toast，零报错。
- **N2 真实 D-Bus 弹窗实拍**：Native `ToastStack` 完整呈现紧急粉红左轨、动作按钮、时间戳、图钉与关闭按钮；点击关闭后平滑退场并重排剩余卡片，通知仍保留在历史中。
- **N3 通知中心交互往返**：点击顶栏铃铛打开 Native 锐角通知中心；依次验证固定（Pin 图钉高亮强调色）、全部已读（卡片与顶栏未读圆点同步清除）、勿扰模式（按钮高亮且顶栏切 `bell-off.svg`）、清空通知（空态 `暂无通知`），所有意图回写 Quick `NotificationService` / `SettingsService` 并即时回读刷新。
- **N4 回退与门槛**：`afloat-ipc native stop` 后状态回退至 `quick` 且 Quick 顶栏与通知 UI 立即恢复；`scripts/check-shell.sh --all` 退出码 `0`（`no QML errors, no service failures`）。

![托管通知中心与 ToastStack 六态实拍](notices.png)

完整时序追踪见 [`notices.txt`](notices.txt)。
