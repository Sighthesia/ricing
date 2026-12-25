# Submenu Surface Motion（二级菜单表面运动契约）

`lazer-ui-style` 在托盘弹层二级子菜单（`native/controls.cpp` 中的 `Flyout::trayPanel` / `Flyout::branch` / `Flyout::updateHover`，数据由 `native/tray.cpp` 提供）上的实现级沉淀。所有规则均经 Wayland 隔离实测验证。

## 表面层级（遮挡式揭示）

子菜单必须垫在一级菜单不透明"脸面"之下，靠遮挡而非透明度隐藏：

- **节点/绘制顺序**：`Flyout::trayPanel` 先把 `sub` 挂入 `root`，再创建一级 `face`（等价 `sub z < face z < 行内容`），保证子菜单从一级脸面背后滑出，绝不压过一级文字或命中区。
- **opacity 恒为 1，不参与动画**：与宿主弹层被顶栏遮挡同一条法则。让 opacity 跟随展开进度会吞掉缩放与位移，读起来像"没有动效"。
- **揭示几何**：锚在近一级菜单的一侧边缘（`setTransformOrigin(submenuLeft ? subRect.w : 0, 0)`），配合缩放 `0.7 + 0.3 * slide.current` 与水平滑出 `subRect.x + (submenuLeft ? 1 : -1) * (1 - slide.current) * subRect.w`，出生时整体藏在一级脸面之下。

## 退场三定律与中途反向

1. **缓入退出曲线**：收起时用 `InOutQuad`（基准 `slow(240ms)` 或按剩余距离缩放到 `max(fast, 500 * |Δ|)`）。单纯 ease-out 会把大部分位移压在前几十毫秒并立即钻入遮挡区，感知上就是瞬间消失。
2. **数据保活直到归零**：开始收起（`collapsing = true`、`slide.target(0)`）时**不得**立即 `path.pop_back()` 或清空条目。提前清数据会让子菜单高度瞬间塌成细条，动画拖的只是空壳；必须在 `collapsing && slide.current == 0` 落定时才弹出 `path` 并重建。
3. **宿主关闭时同步收起**：只在宿主真正进入关闭态（`closing`）时才联动折叠子菜单，不在指针穿越间隙的瞬态防抖期提前折叠。
4. **中途打断原地反向**：子菜单正在收起（`collapsing == true`）时若指针重新回到原父行，不重置 `slide`、不重建节点，直接 `collapsing = false` 并 `slide.target(1)` 从当前 `slide.current` 以 `OutCubic` / `OutQuint` 原地顺滑反转展开；收起过程中扫过多个普通行也只在首次进入收起时触发一次（`if (collapsing) return;`），绝不每行重启时钟。

生命周期必须由显式函数 `Flyout::branch(id, level)` 驱动，不能依赖"选中 ID 变更"回调——否则重悬停同一父行时 ID 未变、无法从收起翻回展开。

## 层级作用域（防自杀）

一级行与二级行共用 `menuRows()`，但"悬停普通行时收起当前子菜单"的规则**只对一级列生效**（`level == 1` / `!h->column`）。若不按列作用域隔离，指针一进入子菜单内的任意普通条目就会立刻把子菜单自己关掉（且无头测试若未模拟真实二级悬停很难暴露）。

## 输入区域与防抖稳定

- **4px 走廊桥接**：一级菜单与二级子菜单之间的间隙必须合成矩形桥接并入 `wl_surface_set_input_region`（见 `native/controls.cpp` `mainRect` 与 `subRect` 间的 `InputRect` 桥），否则指针横穿间隙即触发 Wayland `wl_pointer.leave` 导致弹层意外关闭。
- **根菜单高度平滑**：`Tray::openMenu` 触发 D-Bus `AboutToShow` 刷新条目时，根菜单高度变化需平滑过渡，避免布局重算的单帧塌缩在输入区域上打出空洞、把静止指针判定为离开表面。
- **纵轴锁定（`yLocked`）**：子菜单落定后锁定其 `y` 坐标，防止后台刷新抖动拖移已展开面板把静止指针甩出边界；仅在切换到另一父行重定向时解锁并滑移到新行。

## 跨面板流转与异步高度保持

- **按可见度门控平滑，不按 phase**：子菜单的位置与高度平滑应以 **`slide.current > 0`（可见即可滑）** 门控，而不是只对 `opening`/`open` 相位生效。指针在父行间移动常会短暂扫过普通行进入 `collapsing` 再立刻重开，按相位门控会导致瞬移。
- **重定向不重播揭示**：已有打开分支（`!path.empty()`）时切到新父行，保留当前 `slide.current` 不归零（仅在 `!hadBranch` 时 `slide.jump(0)`），只更新锚点与条目。
- **异步 `heldHeight` 保持**：切换父行后若 `AboutToShow` 尚未返回新条目（测量高度 `≤ 20px`），暂沿用上一子菜单高度直到数据到达，防止子菜单先塌陷再弹回。

## 一级菜单与叶子项退场对齐

- 宿主关闭退场与二级收起使用协调的缓入/缓出语言（宿主打开 `OutQuint`，满开退场 `InQuad` / 半开中途退场 `OutCubic`，按剩余距离缩放且不低于 `fast`；二级打开 `OutCubic`、收起 `InOutQuad`），打开响应果断（避免过慢滑入让可交互区长时间停留在窄条上）。
- 点击二级叶子项（`level > 0`）时通过 `leafDismissPending` 先收完子菜单至 `slide.current == 0`，再调用 `host.dismiss()` 关闭宿主，确保用户完整看到收回动作。

## 诊断清单

- **退场"看不见"** → 依次查：`opacity` 是否绑了进度；退场曲线是否误用纯 ease-out；`branch(-1, 0)` 是否提前 `path.pop_back()` 清了数据；宿主是否跳过 `leafDismissPending` 直接 `dismiss()`。
- **变形"瞬移"** → 查位置/高度插值门控是否按 phase 过滤，或重定向时误调了 `slide.jump(0)`。
- **高度"细条/塌陷"** → 查收起时是否提前清数据源，以及 `AboutToShow` 异步空载期是否保持 `heldHeight`。
- **横穿间隙闪退** → 查 `wl_surface_set_input_region` 是否包含 `mainRect` 与 `subRect` 之间的走廊 `InputRect` 桥，以及 `AboutToShow` 刷新期间根菜单是否瞬间缩高。
- **移入二级即消失** → 查 `updateHover()` 的折叠逻辑是否严格限定在主列（`!h->column`）。
