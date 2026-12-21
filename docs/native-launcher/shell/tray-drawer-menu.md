# 系统托盘收起抽屉的图标菜单

## 问题与修复

- 收起抽屉（`Flyout::drawer()`）原先整行只有一个 `Action::TrayIcon`，左键经 `Controls::click({Control::Item}, BTN_LEFT)` 处理：`ItemIsMenu=false` 的应用（多数常驻程序）会直接激活主操作并关闭弹层，行尾虽然画了 `chevron-right` 却只是装饰，右键也被 `Flyout::pointer` 忽略，导致收起图标无法进入其 DBusMenu。
- 修复（对齐 Quick `BarTrayDrawerContent.qml`）：行尾拆出独立的 34px 菜单按钮（`Action::TrayMenu`），点击打开该托盘的 `Control::Item` 菜单弹层；抽屉行支持右键同样打开菜单；`ItemIsMenu=true` 的图标左键仍直接进入菜单，普通图标左键仍激活主操作。

## 验证

隔离 Niri + 私有 D-Bus + `lab-tray/tray_fixture.py`（`ItemIsMenu=false` 的 `Probe tray A/B`，含 Network/Audio 嵌套子菜单），`AFLOAT_NATIVE` 指向 worktree 构建产物，日志与截图在 `lab-tray/runs/tray-3/`：

- `01-bar` → 点击顶栏托盘抽屉箭头：`popup_open type=3`，抽屉两行右侧各带独立菜单按钮（`02-drawer.png`）。
- 点击 A 行菜单按钮：`tray_menu key=...` → `popup_open type=2`，标题 `Probe tray A`，夹具收到 `/MenuA` 的 `GetLayout`（`03-item-menu.png`）。
- 点击 `Network` 行：`menu_branch id=3 depth=1`，子菜单出现在主菜单左侧且 4px 走廊可穿越（`04-submenu.png`）；点击首个子项后夹具记录 `/MenuA event 301: clicked` 并 `popup_closing`（`05-after-click.png`）。
- 重新打开抽屉并右键 B 行：`tray_menu` → `popup_open type=2`，标题 `Probe tray B`（`06-right-click-menu.png`）。
