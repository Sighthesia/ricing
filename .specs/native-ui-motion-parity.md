# Native UI & 动效与 QuickShell 对齐规格

> **状态**：已实现并完成回归验收（2026-12-20）。在完成 `bar-fidelity` 与 `clock-fidelity` 后，针对 QuickShell 与 Native 之间剩余的高感知 UI 与动效差异分批对齐。不改 Quick 代码，不触碰真实配置桶与日用入口。

## 目标与验收标准（AC）

- **AC-01（MotionTokens 与缓动原语）**：`native/style.h` 补齐 Quick `MotionTokens` 关键时长常量（`instant=70`、`page=320`、`settingsSlide=600`、`notificationEntrySlide=500`、`notificationEntryFade=200`、`notificationFlingFade=600`、`notificationSpringBack=800`、`entryFlashDuration=2000`、`glowSweep=700`、`barFillSettle=220`）及标准缓动函数（`OutQuad`/`InQuad`/`OutCubic`/`OutQuart`/`InSine`）；`Tween` 支持按缓动类型插值（默认 `OutQuint` 保持兼容）；`native/panel.cpp` 幕布入场波浪改用 `OutSine`。
- **AC-02（弹层入场/退场节奏）**：`native/controls.cpp` 顶栏弹层入场/退场对齐 `MotionTokens.settingsSlide`（600ms），入场 `OutQuint`、退场 `InQuad`（中断时按剩余进度缩放时长）。
- **AC-03（通知 Toast 滑入、重力甩出与堆栈缓动）**：`native/cards.cpp` Toast 入场从完整宽度滑入（500ms `OutQuint`）+ 独立 200ms 淡入；退场改为物理甩出（左向初速度 + 重力加速度 `0.005 px/ms²` + 随位移旋转 + 600ms 淡出）；拖拽松手回弹 `800ms`；堆栈位移 `160ms OutCubic`。
- **AC-04（顶栏 Workspaces 拖尾与 ActiveWindow 防抖）**：`native/bar.cpp` 工作区活动指示条复用 `launcher::Trail`（头 `160ms` / 尾 `480ms` 弹性拖尾）；ActiveWindow 切工作区增加 `120ms` 桌面态防抖（`desktopHold`）。
- **AC-05（回归与门禁）**：`meson compile` 0 错误、`scripts/check-theme-tokens.sh`、`scripts/native-inventory.py`、`git diff --check` 全过；`lab-m7` candidate 17/17、`lab-handoff` managed 18/18 全部通过；构建新 release bundle 并安装到 `~/.local/share/afloat/current`。


## 验收记录（2026-12-20）

- **已实现**：
  - `native/style.h`：补齐 `MotionTokens` 关键时长常量与 `OutQuad`/`InQuad`/`OutCubic`/`OutQuart`/`OutSine`/`InSine` 缓动原语，`Tween::advance` 支持按缓动类型插值。
  - `native/panel.cpp`：启动器幕布入场波浪改用 `easeOutSine`（对齐 `LauncherSurface.qml`）。
  - `native/controls.cpp`：顶栏弹层入场/退场改用 `settingsSlide`（600ms）`OutQuint` / `InQuad`，中断时按剩余距离比例缩放时长。
  - `native/cards.cpp`：通知 Toast 入场改为完整宽度滑入（500ms `OutQuint`）+ 独立 200ms `OutQuad` 淡入；退场改为物理重力甩出（初速度 + `gravity=0.005 px/ms²` + 随位移旋转 + 600ms 淡出）；拖拽松手回弹 `800ms`；堆栈位移 `160ms OutCubic`。
  - `native/bar.cpp`：工作区活动指示条复用 `launcher::Trail`（头 `160ms OutQuad` / 尾 `480ms OutSine` 弹性拖尾 + 切换脉冲）。
- **回归与门禁**：`meson compile` 0 错误、`scripts/check-theme-tokens.sh`、`scripts/native-inventory.py`、`git diff --check` 全过；`lab-m7` candidate **17/17**、`lab-handoff` managed **18/18** 全部通过。
- **后续可选二期**：顶栏 ActiveWindow/Media 落字与跑马灯、Notifications 未读双行摘要展开、弹层跨组件水平 seam 切换与悬停意图（hover intent）。
