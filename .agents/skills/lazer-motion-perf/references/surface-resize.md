# 逐帧昂贵边界与子像素步进

定位并修复两类持续性掉帧与抖动：一是每帧把变化的几何量推过昂贵提交边界；二是在分数缩放下对运动中的逻辑坐标做整数取整。

## 1. 固定昂贵外边界，只动画内部场景节点

平滑动画每帧只做廉价的场景树变换（已有 `Node` / `Box` / `Label` 的位置、尺寸、透明度、裁剪）。以下边界**不可逐帧变更**：

- **顶层 `wlr-layer-shell` 表面尺寸**：每帧调用 `zwlr_layer_surface_v1_set_size` 都会触发合成器 `configure` 往返与 EGL 缓冲区重分配，帧间隔从 ~16ms 飙升至 44–88ms。
- **Wayland 合成器区域提交**：每帧重建并提交 `wl_surface_set_input_region` / `opaque_region` 或合成器 blur/mask 区域会跨协议边界引入抖动。
- **每帧重建大棵场景节点或纹理图**：动画热路径中反复销毁重建子节点、重复解码图片或重测整段文本，会制造周期性长帧。

### 正确做法

- **外定内动**：把 `wlr-layer-shell` 表面固定在足够容纳最大展开态的常量尺寸，透明余量靠状态切换的 input region 透传；只动画内部 Noctalia 节点几何并用 `setClipChildren(true)` 约束可见范围（对照同工程已平滑的 `Flyout` / `RightSidebar` 表面）。
- **独立钉住 `exclusive_zone`**：固定尺寸的大表面仍通过 `zwlr_layer_surface_v1_set_exclusive_zone` 只保留静息高度，避免展开时触发桌面窗口回流。
- **热路径零重建**：静息布局时挂载好节点（如 `SpectrumView` 一次性挂载 48 个 `Box` 与 48 个 `RectNode`），每帧仅调用 `lazer::place()` / `setOpacity()` / `setFill()` 更新已有节点。
- **侧边预览与详情区先钉槽位再装载荷**：模式打开时立即固定预览区宽度，等宿主几何稳定后再启动大图解码、长文本排版或滚动状态初始化。

## 2. 分数缩放下禁止对运动中的逻辑坐标 `std::round()`

在 HiDPI 分数缩放（如 `1.75× @ 90Hz`）下，慢速平移或槽位变形每帧只移动零点几个逻辑像素：

- **反模式**：每帧把坐标写成 `std::round(-off)`、`std::round(m.baseY + g.curY)` 或 `std::round(sm->x.current)`。在 `1.75×` 缩放下，逻辑整数步进被量化成 `0 / 2 / 0 / 2` 物理像素的周期性跳步，肉眼明显抖动。
- **正确做法**（已验证于 `native/bar.cpp` commit `4b482905`）：
  - 跑马灯滚动（`m.label->setPosition(-off, m.baseY)`）与下落字形（`g.node->setPosition(g.x, m.baseY + g.curY)`）直接传浮点逻辑坐标。
  - 顶栏槽位弹性变形（`sm->x`、`sm->w`）在动画进行中保持浮点值，仅在落地静止时取整：
    ```cpp
    const float sx = mx ? sm->x.current : std::round(sm->x.current);
    const float sw = mw ? sm->w.current : std::round(sm->w.current);
    lazer::place(*sm->clip, sx, 0.f, std::max(1.f, sw), float(bar.height()));
    ```
  - Noctalia 的 `CairoTextRenderer::draw()` 已在物理缓冲区缩放尺度上对齐绘制，无需在逻辑坐标层二次取整。

## 排查清单与二分验证

在动任何缓动参数之前，先核对下表：

| 检查项 | 命中后果 |
|---|---|
| 动画值是否喂给 `zwlr_layer_surface_v1_set_size`？ | 每帧 reconfigure 往返 → 40–90ms 毛刺。钉死表面尺寸。 |
| 是否每帧调用 `wl_surface_set_input_region` 或提交模糊/遮罩区域？ | 协议提交拖慢帧节奏。按状态切换或合并提交。 |
| `prepare()` / `tick()` 是否每帧销毁重建 `Node` 或重新调用 `measure()`？ | 分配与 Pango 排版抖动。节点复用，变化时再重建。 |
| 滚动或变形中的 `setPosition` / `place` 是否套了 `std::round()`？ | HiDPI 分数缩放下物理像素 `0/2/0/2` 跳步。运动中去取整。 |

### 验证步骤

1. **逐帧间隔探针**：在 `prepare()` 或动画推进处用 `micros()` 记录相邻帧增量并输出 `trace()`（`mono_us=...`）。稳定 ~11–16ms 为正常，周期性 40–90ms 即真实卡顿。
2. **单变量二分**：每次只临时中和一个嫌疑项重新采样——先冻结 region 提交，再跳过节点重建，最后钉死表面尺寸；哪一项让毛刺消失，哪一项就是主因。
3. **跨槽位污染检查**：若某元素动画时，无关兄弟槽位也每帧重排或重绘，说明共享了重建路径或外层尺寸边界。
4. **隔离复现**：用 `isolated-niri-verify` 配合 `afloat-native-ipc` 触发状态切换，不依赖手动鼠标拖动，并在测试后移除临时探针。
