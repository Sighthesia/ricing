# Native 顶栏 Hover 弹层样式与交互对齐规格（P0 + P1）

> **状态**：已实现并完成回归验收（2026-12-20）。对齐 QuickShell `BarPopupHost.qml`、`BarPopupIdentity.qml`、`BarPopupMotion.js` 与 `LazerSettings*` 控件规范；不改 Quick 代码，不触碰真实配置桶与日用入口。

## 验收标准（AC）

- **AC-01（Header 双层色阶与排版）**：Header 高 48px，独立背景色（`settingsRail` 色阶，与正文 `paper` 区分），移除左侧 4px accent 竖条与底部 1px 分隔线；16px 图标 + 13px Bold 标题；右侧 32×32 直角关闭按钮。
- **AC-02（Lazer 30px 厚槽滑块）**：Volume / Brightness 滑块改为 30px 高厚槽（`radius: 4`）+ 10×30px 竖条胶囊滑块（`radius: 5`）。
- **AC-03（统一宽度、Toggle 与列表项）**：常规弹层宽度统一对齐 260px（Audio/Network/Bluetooth/Brightness/Battery/Tray），padding 8px；Toggle 改为 44×20px（`radius: 10`）无圆球纯胶囊；列表项圆角 6px、常规行高 36px、移除 Audio 选中态左侧 3px 竖条。
- **AC-04（跨弹层 320ms 水平 Seam 切换与形变）**：弹层已打开时切换到另一弹层不再 `reveal.jump(0)` 垂直重开，而是通过 `320ms OutCubic` 同步插值外框 `x / w / h` 并水平滑入新面；已打开状态下 hover 切换延迟缩短至即时响应（≤ 20ms）。
- **AC-05（回归、门禁与发布）**：`meson compile` 0 错误、`check-theme-tokens.sh`、`native-inventory.py`、`git diff --check` 全过；`lab-m7` candidate 17/17、`lab-handoff` managed 18/18 通过；提交并打包安装新 release。


## 验收记录（2026-12-20）

- **已实现（`native/controls.cpp`）**：
  - Header 改为 48px 双层色阶独立底色（`railBg`），移除左侧 4px accent 竖条与底部 1px 分隔线，16px 图标 + 13px Bold 标题，右侧 32×32 关闭按钮。
  - Audio / Brightness 滑块改为 30px 厚槽（`radius: 4`）+ 10×30px 竖条胶囊滑块（`radius: 5`）。
  - Brightness / Battery / Network / Bluetooth 弹层宽度统一 260px（Audio 300px）；Network / Bluetooth Toggle 改为 44×20px（`radius: 10`）无圆球纯胶囊；列表项圆角 6px、行高 36px，移除 Audio 选中态左侧 3px 竖条。
  - `Flyout` 实现跨弹层 `320ms OutCubic` 外框 `x / w / h` 同步形变切换（不再 `reveal.jump(0)` 垂直重开）；已打开状态 hover 切换延迟缩至 15ms，离开关闭延迟对齐 100ms。
- **回归与门禁**：`meson compile` 0 错误、`scripts/check-theme-tokens.sh`、`scripts/native-inventory.py`、`git diff --check` 全部通过；`lab-m7` candidate **17/17**、`lab-handoff` managed **18/18** 全部通过。
