# M5 · 托管通知中心与 Toast 弹窗交接（`bar-notices:1`）

对应 `.specs/native-migration.md` AC-10 第一步（先迁通知 UI，暂由 Quick `NotificationService` 保持唯一 `org.freedesktop.Notifications` D-Bus 拥有者与历史写入者，避免总线切换竞态与丢通知）；不修改日用启动入口。

## 协议与边界

- **能力协商**：托管模式 `mounted` 后发送 `bar-notices:1`。旧版 `1a72bba6` 不订阅，Quick 保留 `NotificationHost` 与 `notificationCenterOverlay`。
- **单显示者**：当 `NativeBridge.barActive && NativeBridge.barNoticesRequested` 为真时，Quick `NotificationHost` 隐藏且释放输入遮罩；由 `NativeBridge.qml` 通过 `bar-notices:<JSON>` 同步 `dnd`、`position`、活跃弹窗与历史列表（最多 40 条，不把正文写入常规日志），由 Native `ToastStack` 渲染实时弹窗、`Flyout::notificationCenter` 渲染通知中心。
- **意图回流（无双发、无静默丢失）**：
  - `notice-dnd:<0|1>`、`notice-mark-read`、`notice-clear`
  - `notice-dismiss:<encodedKey>`、`notice-remove:<encodedKey>`、`notice-pin:<encodedKey>`、`notice-invoke:<encodedKey>:<encodedAction>`
  - 到期弹窗由 `NotificationService.popupCloseRequested` 触发自动收口（`dismissPopup`），Native `ToastStack` 同步播放退场动效。

## 验收条件

- [x] N1 **能力协商与单显示者**：新子进程订阅 `bar-notices:1` 并收到 `ack`；Quick `NotificationHost` 隐藏且无双份弹窗；旧版 `1a72bba6` 不订阅且零报错。
- [x] N2 **真实 D-Bus 弹窗（ToastStack）实拍**：隔离 Niri 中经 `notify-send` 发送普通通知与带动作按钮的紧急通知 → Native `ToastStack` 正确绘制卡片、紧急色条与动作按钮 → 点击关闭/超时后平滑退场，历史保留。
- [x] N3 **通知中心交互往返**：点击顶栏铃铛打开 Native 通知中心 → 实拍展示历史列表与未读圆点 → 依次验证「固定（Pin）」「全部已读」「勿扰模式」「清空通知」回写 `NotificationService` / `SettingsService` 并原地刷新。
- [x] N4 **回退与门槛**：停止托管（`native stop`）后 Quick `NotificationHost` 无缝恢复；全程 `scripts/check-shell.sh --all` 退出码 0。
