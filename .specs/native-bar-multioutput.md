# M3 · 托管顶栏多输出生命周期（创建/销毁、缩放、热插拔、主屏切换）

按 `.specs/native-migration.md`（AC-06 / AC-07）与 `.specs/native-neon-handoff.md`，在独立分支与私有隔离环境中实现逐输出 `Bar` 生命周期，再按能力协商放行多输出托管，不修改日用启动入口。

## 架构与边界

- **共享服务单实例**：`BarSettings`、`StatusSource`、`Controls`（音频、托盘、媒体、通知、单活动 `Flyout`、`ToastStack`）、`Niri`、`AppIndex`、`Sources` 与 `Panel` 保持每进程单实例；绝不为每个显示器重复建立 PipeWire、D-Bus 或后台线程。
- **逐输出 `Bar`**：每个 `wl_output*` 拥有独立 `Bar` 实例，显式传入 `zwlr_layer_shell_v1_get_layer_surface(..., targetOutput, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "afloat-native-bar")`，各自持有独立的独占区、配置尺寸、缩放倍率、`FullscreenReveal` 状态机、输入区、场景图与按输出过滤的工作区/活动窗口视图。
- **弹层与启动器归属**：`Flyout`、`ToastStack` 与 `Panel` 均显式绑定到目标 `wl_output*`；打开弹层或启动器仅固定对应输出上的 `Bar`，不影响其他输出的全屏隐藏状态；输出移除（`m_outputRemovedCallback`）时在 `wl_output_release` 前同步销毁归属该输出的 `Bar`、`Flyout`、`ToastStack` 与 `Panel`，杜绝悬空代理与孤儿层。
- **多输出能力协商**：
  - 新子进程在 `hello:1:ordered-receipts[:bluetooth]:multi-output` 声明多输出能力。
  - `NativeBridge.qml` 对多屏保留保护守卫：仅当 `screens.length === 1` 或子进程声明了 `multi-output` 时允许交接；未声明 `multi-output` 的旧版二进制在多屏下于 `yielded` 之前被拒绝，或在屏幕数从 1 增至 ≥2 时退出并由 Quick 接管所有栏。
  - 仅在私有双输出环境通过 O3 后启用该多输出放行条件。

## 验收条件

- [x] O1 **共享服务 + 逐输出 `Bar` 重构**：`BarSettings`、`StatusSource`、`Controls` 脱离单 `Bar` 实例共享；每输出独立 `Bar`、`wl_output` 绑定、工作区/活动窗口过滤与 `FullscreenReveal`；`Flyout`/`ToastStack`/`Panel` 均支持按 `wl_output*` 绑定与清理。
- [x] O2 **多输出能力协商与旧版守卫**：新子进程广播 `multi-output`；旧版 `1a72bba6` 在单屏正常挂载，在双屏下被 `NativeBridge` 于 `yielded` 前拒绝且 Quick 保持双栏无闪烁、无报错。
- [x] O3 **私有双输出实测（创建、缩放、主屏切换、热拔插、销毁与焦点）**：在私有 `kwin_wayland --virtual --output-count 2` + `kscreen-doctor` 中验证双输出各自映射独立 `Bar`、独占区与缩放（`1.25×` ↔ `1.0×`）、主屏切换、热拔除 `Virtual-1`（含其上活动 `Bar`/启动器/弹层同步清理）与热插回自动重建，及完整退出无孤儿层。
- [x] O4 **私有 Niri 回归与回退**：在私有 Niri 中复验单屏托管全屏自动隐藏/边缘唤回/弹层穿越/启动器、`niri msg output winit scale 1.25 -> 1.0` 动态缩放、热改布局与 `native stop` 回退 Quick，`check-shell.sh --all` 零报错。

实测记录见 [docs/native-launcher/shell/multioutput.md](../docs/native-launcher/shell/multioutput.md)。
