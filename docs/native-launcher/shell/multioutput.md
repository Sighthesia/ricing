# M3 · 托管顶栏多输出生命周期与动态缩放实测

**结论：每输出独立 `Bar` 创建/销毁、共享单实例后端服务（`BarHost`）、单输出分数缩放、主屏切换、热拔插重建、旧版多屏能力守卫及 Niri 回归均已通过隔离实测。** 不修改日用启动入口；真实物理多屏热插拔仍须在真机环境单独复核。

## 双输出隔离实测（`Virtual-0` + `Virtual-1`）

私有 `kwin_wayland --virtual --output-count 2 --width 1024 --height 640`（AMD Radeon GPU）、私有 session D-Bus、`DBUS_SYSTEM_BUS_ADDRESS=unix:path=/nonexistent`。完整事件流见 [multioutput.txt](multioutput.txt)。

- **双输出创建与挂载**：同时创建 `Virtual-0` 与 `Virtual-1` 两套独立 `Bar`（各自独立 `zwlr_layer_surface_v1`、`1024×48` 配置、独占区与输入区），待两屏均完成 `bar_frame_callback` 后上报 `mounted`，`native status` 为 `desktop`，`check-shell.sh --all` 退出码 0（0 QML 报错、0 服务失败）。
- **独立分数缩放**：`kscreen-doctor output.Virtual-1.scale.1.25` 仅触发 `Virtual-1` 的 `bar_scale scale=1.250` 与 `bar_configure width=819 height=48 scale=1.250`（输入区同步更新为 `819×48`），`Virtual-0` 不受影响；切回 `1.0` 恢复 `1024×48`。
- **主屏切换与启动器归属**：互换 `Virtual-1` / `Virtual-0` 优先级无崩溃或重复条；打开启动器仅固定目标输出（`bar_reveal output=Virtual-0 reason=panel_open pinned=1`），关闭后正常释放并 `unmapped`。
- **热拔插与销毁**：`kscreen-doctor output.Virtual-1.disable` 在 `wl_output_release` 前同步触发 `bar_output_removed output=Virtual-1 reason=hotplug remaining=1`，剩余 `Virtual-0` 持续运行（`desktop`）；`output.Virtual-1.enable` 后自动重建 `Virtual-1` 顶栏、绑定 `output=Virtual-1` 并完成首次 `bar_frame_callback`；`native stop` 正常回退 `quick` 并退出。
- **旧版多屏守卫**：旧版 `1a72bba6` 在双输出启动时，因未在 `hello:` 中声明 `multi-output`，被 `NativeBridge.qml` 在 `yielded` 之前拒绝（`[native] child lacks multi-output support; keeping Quick`），Quick 保持双栏无闪烁、无循环重启。

## Niri 动态缩放与全屏回归

私有 Xvfb/Niri（`winit`，1280×800）中复验整套全屏自动隐藏/边缘唤回/弹层穿越/启动器/回退，以及 `niri msg output winit scale 1.25` ↔ `1.0` 动态缩放（`1280×48 @ 1.0` → `1024×48 @ 1.25` → `1280×48 @ 1.0`），`check-shell.sh --all` 退出码 0。

![Niri 1.25x 分数缩放托管顶栏实拍](scale-125.png)

## 未验证项

- 真实物理多显示器（不同分辨率/刷新率/DPMS 休眠唤醒）与 Niri 原生多输出工作区跨屏拖拽需在真机多屏环境补测（本机嵌套 Niri 单 winit 窗口无法同时开启两路 Niri 输出，故双输出生命周期在私有 `kwin_wayland --virtual --output-count 2` 验证）。
