# 统一左右侧边栏底座、可折叠设置分类与跨页搜索实施计划

**对应设计**：`docs/superpowers/specs/2026-12-29-unified-sidebar-search-design.md`（Approved 2026-12-29）
**硬约束与验收清单**：`.specs/unified-sidebar-search.md`

---

## 现状关键锚点

| 现有事实 | 位置 |
|---|---|
| 右侧栏 surface / rail / sectionHost / sub-drawer / fling | `native/right_sidebar.h`, `native/right_sidebar_impl.h`, `native/right_sidebar.cpp`, `native/right_sidebar_pages.cpp` |
| 左侧设置页（寄生在全屏 `Panel` 内，保留行节点、月牙重置、下拉、壁纸预览） | `native/preferences.h`, `native/preferences.cpp`, `native/panel.cpp:503-526,852,1004,1363,1834` |
| 设置模型构建（6 分类：外观/顶部栏/通知/操控/电源/组件） | `native/standalone_prefs.cpp`, `native/apps.h`, `native/apps.cpp:470-535` |
| 侧栏持久化键（右栏既有） | `ui.notificationCenterSidebarExpanded`, `ui.sidebarSectionLayoutJson`（`native/right_sidebar.cpp:50-103`） |
| 顶栏入口、IPC 与焦点回调 | `native/controls.{h,cpp}`, `native/main.cpp:1197-1315,1462-1510,1795-1815` |
| 公共视觉/控件 Token | `native/style.h`, `native/feedback.h`, `native/ui_controls.h`, `native/editor_feedback.h`, `native/launcher_motion.h` |
| 构建定义 | `native/meson.build` |

---

## 阶段 1：纯逻辑契约与设置模型扩展

**目标**：在不破坏现有可运行二进制的前提下，先落地稳定分类键与无 UI 依赖的核心算法，并用独立 C++ 单元测试锁死几何、折叠、范围与 `Esc` 逻辑。

1. **设置模型新增稳定 `sectionKeys`**
   - `native/apps.h`：`AppIndex::Preferences` 新增 `std::vector<std::string> sectionKeys`。
   - `native/apps.cpp`：`setPreferences()` 解析可选 `"sectionKeys"` 数组（长度须与 `sections` 一致）；旧托管快照未提供时自动按索引回退生成 `"section-0"`…，确保 `--managed-*` 100% 兼容。
   - `native/standalone_prefs.cpp`：导出 `"sectionKeys": {"appearance", "bar", "notifications", "controls", "power", "widgets"}`。
2. **新增 `native/sidebar_search.h`（纯头文件逻辑）**
   - `SidebarEdge { Left, Right }` 与镜像布局计算：
     - `computeRevealX(edge, surfaceW, railW, contentW, progress)`（双层 OutQuint/InQuad 坐标）
     - `computeInputRegion(edge, surfaceW, surfaceH, railW, contentW, closing)`
     - `canCoexist(outputW, leftMaxW, rightMaxW)`（`>= 1140px`）
   - 范围与搜索状态机：
     - `SearchScope`（`All` / `Page(int)`），`pageCount < 2` 时强制单页且 `scopeBandVisible = false`
     - `resolveEscapeStep(...)` 严格实现 7 级 `Esc` 退栈顺序
   - 折叠状态与搜索临时展开管理：
     - 用户持久态 `userCollapsed[pageKey]` 与搜索期临时覆盖分离，清空搜索 100% 还原用户折叠态
     - JSON 读写辅助函数（`ui.leftSidebarExpanded`、`ui.leftSidebarSectionLayoutJson`、`ui.leftSidebarCollapsedSections`、`ui.rightSidebarCollapsedSections`，不触碰右栏既有键名）
   - 通用 `SearchHit` 结构体与大小写/空白折叠子串匹配辅助。
3. **验证与提交**
   - 编译运行临时测试（`-std=c++23 -Wall -Wextra -Werror`）覆盖镜像坐标、共存阈值、折叠恢复、范围切换和 7 级 `Esc` 顺序；确认主工程增量编译通过后提交 `feat(sidebar): add shared sidebar geometry, scope, and section persistence helpers`。

---

## 阶段 2：抽取 `SidebarShell` 公共底座并迁移 `RightSidebar`

**目标**：把 `RightSidebar` 的外壳能力抽成左右镜像通用的 `SidebarShell`，让 `RightSidebar` 成为其第一个实例并保持全部既有能力零回归。

1. **新增 `native/sidebar_shell.h` 与 `native/sidebar_shell.cpp`**
   - **Surface & Layer-Shell**：支持 `SidebarConfig { edge, layerNamespace, innerReserveW, railExpandedKey, layoutJsonKey, collapsedJsonKey }`；暴露 `setInsets(int top, int bottom)` 热更新 `zwlr_layer_surface_v1_set_margin` + `wl_surface_commit`。
   - **唯一 `InputDispatcher` + `ActiveEditor` 仲裁**：
     - 持有 Surface 级 `InputDispatcher` 绑定 `TextInputService`；
     - 统一管理 `ActiveEditor { None, TopSearch, DispatcherField, LegacyClientField }`，切换前强制释放旧焦点与 IME preedit；
     - 自动切换 `ON_DEMAND` ↔ `EXCLUSIVE`（关闭时 `NONE` + `stopKeyRepeat()`）。
   - **常驻顶部搜索区（不被 `rebuild` 销毁）**：
     - `52px` `searchBand`（`look.railInk`、直角全宽、Noctalia `Input` + `EditorFeedback` + 右侧放大镜/清空按钮 + 动态占位符）；
     - `0 ↔ 30px` `scopeBand`（`240ms OutQuint`，仅在 `pages.size() >= 2` 且聚焦/有词/锁定单页时展开；分段标签 + 实时命中数 + 0 命中变灰 + `launcher::Trail` 下划线）。
   - **镜像导航栏 + 二级子菜单 + 折叠分类区块宿主**：
     - 复用现有 `kRailExpandedW=170` / `kRailCollapsedW=70`、LTR 内部排版、按 `edge` 镜像折叠箭头方向；
     - 复用 `.specs/sidebar-submenu-scroll-activation.md` 视口多选高亮、长短竖条、二点折叠与拖拽排序；
     - `beginSection` / `finishSection` 支持按页定制 `bodyInsetX` / `bodyW`（默认 `22 / 356`），接入折叠状态持久化与搜索临时展开；
     - 承载 `600ms` 页面切换波浪动画、水平滑入子抽屉（`drawerT`）、底栏快捷动作槽与滚动条。
   - **页面接口 `SidebarPage`**：定义 `PageMeta`、`SubSectionDef`、即时构建 / 常驻节点挂载回调、`collectSearchHits(query)`、`buildFiltered(query)`、`onJumpToHit(hit)`、生命周期钩子（`onPageActivated` / `onSectionCollapsed` / `onLookChanged` / `onClosing`）。
2. **迁移 `RightSidebar`**
   - `native/right_sidebar.{h,cpp}` 与 `native/right_sidebar_impl.h` 改为组合 `SidebarShell`（`Edge::Right`、`innerReserveW = 360`、`"afloat-notification-center"`），保留通知抛飞层、分批清空、音频/网络/蓝牙子抽屉、电量图、日历翻页时钟。
   - 更新 `native/meson.build` 加入 `src/sidebar_shell.cpp`。
3. **验证与提交**
   - `meson compile` 全 4 个二进制 0 错误 0 警告；隔离 Niri 冒烟验证右栏 6 页切换、折叠持久化、拖排、子抽屉、通知抛飞正常。提交 `refactor(sidebar): extract shared SidebarShell and migrate RightSidebar`。

---

## 阶段 3：右侧栏顶部跨页搜索与 6 页原地过滤

**目标**：打通 `SidebarShell` 跨页命中列表与右侧全部 6 页的搜索索引与原地过滤。

1. **跨页搜索视图（`scope == All` 且 `!query.empty()`）**
   - 在 `SidebarShell` 内实现按页分组的可折叠命中列表（`48px` 页头含图标、页名、命中数、`前往 →` 按钮；统一 `cardBg` 命中卡含图标、标题、子分类/上下文副标题、右侧实时状态；支持 hover、按压缩放、`ClickFlash` 与键盘 `Up/Down/Enter`）。
   - 点命中项：清空搜索 → 切到目标页 → 展开目标子分类 → 滚动定位并触发 `ClickFlash`。
   - 点组头「前往 →」：保留搜索词，将范围切到该页并进入原地过滤模式。
   - 跨页视图下跳过常规单页 `recomputeViewportSections`；点导航栏页项直接切页并带词原地过滤；输入开始时自动收起打开的子抽屉。
2. **6 页搜索提供者与单页原地过滤（`native/right_sidebar_pages.cpp`）**
   - **通知**：跨全部历史搜 `appName` / `summary` / `body`（不局限于 `stickyOnly`，置顶加标记），单页模式原地渲染真实通知卡，命中跳转滚到对应卡片。
   - **音频**：首次跨页搜索若 `host.audio == nullptr` 自动按需初始化；搜输出/输入设备、硬件端口、应用播放/录制流、声卡配置及固定词（音量/静音）。
   - **网络**：单页搜索隐藏顶部纯状态卡；搜 Wi-Fi SSID、有线连接、VPN、已保存配置及固定控件（Wi-Fi/隐藏网络/有线/VPN）。
   - **蓝牙**：单页搜索时顶部蓝牙主开关/可发现开关参与匹配；搜已配对与附近设备的 `alias` / `name` / `address`。
   - **电池**：单页搜索隐藏顶部纯电量状态卡；搜健康/历史/电源选项（电源模式、界面节能及 3 子项、充电保护/限充/定时充满、合盖保持运行）。
   - **日历**：跨全部已存储日程日期搜标题/日期/时间（点击跨页命中自动切 `selectedDate`/`viewYear`/`viewMonth` 并展开 `"agenda"`），以及世界时钟城市/时区与滴答清单订阅。
3. **验证与提交**
   - 编译并在隔离 Niri 验证：空态 `52px`、聚焦/输入滑出 `30px` 范围条与计数、`全部` 跨页命中+跳转+「前往 →」、6 页各自单页原地过滤+折叠分类临时展开/清空还原、`Esc` 逐级退出。提交 `feat(sidebar): add selectable-scope cross-page search to RightSidebar`。

---

## 阶段 4：常驻节点 `SettingsPage` 与独立 `LeftSidebar`

**目标**：把设置行渲染/编辑抽取成可插拔的 `SettingsPage`，接入 `SidebarShell` 形成独立左锚定 `LeftSidebar`，实现 6 个子分类可折叠、可拖排与导航联动。

1. **新增 `native/settings_page.h` 与 `native/settings_page.cpp`**
   - 复用/抽取 `native/preferences.cpp` 的行挂载、绘制与编辑提交逻辑（`toggle`、`slider` + `SliderTick` + 双击滑块复位、行内展开 `choice` 下拉、`text` + `Input`/`EditorFeedback`、`cards` 4 列色板卡、`wallpaperPreview` 实时视差画布、月牙默认按钮 `28px + cardRadius`、`ConfigStore` 直写、`power_policy::applyEnergyOptionValue`、`gestureRevision`/`editRevision` 防冲刷守卫）。
   - 接入 `SidebarShell` 折叠区块：
     - 使用 `bodyInsetX = 8, bodyW = 384`（行卡 `356px` + 右侧月牙 `28px` + 右留白 `8px` = `400px` 零裁切）；
     - 去掉旧版非当前区块 `s.dim` 暗罩；
     - 表头右侧有非默认项时显示 `N 项已改`（`look.accent`）；
     - 行内 `choice` 下拉展开平滑增高所属分类 `bodyContentH`；折叠分类时先关闭其内下拉菜单或结束行内文本编辑；
     - 搜索时匹配分类标题或行 `title`/`key`/`keywords`/`labels`/`cards`，命中折叠分类临时展开，清空恢复原状。
   - 保留 `native/preferences.cpp` 中的 `PreferencesPage` 仅服务 `--managed-launcher` / `--managed-shell` 回滚路径。
2. **新增 `native/left_sidebar.h` 与 `native/left_sidebar.cpp`**
   - 实例化 `SidebarShell`（`Edge::Left`、`innerReserveW = 0`、`"afloat-left-sidebar"`、持久化键 `ui.leftSidebarExpanded` / `ui.leftSidebarSectionLayoutJson` / `ui.leftSidebarCollapsedSections`）。
   - 注册一级页 `0` = `{ "settings", "设置", "icons/settings.svg" }`；单页时 `scopeBand` 高度自动为 `0px`，未来加第 2 页零改造即自动激活跨页搜索与范围条。
   - 暴露 `focusRow(int rowIndex)`（自动展开对应分类、滚到行并触发 `ClickFlash`）与 `preferencesChanged()`。
   - 更新 `native/meson.build` 加入 `src/left_sidebar.cpp`、`src/settings_page.cpp`。
3. **验证与提交**
   - `meson compile` 全量零警告通过。提交 `feat(sidebar): build LeftSidebar and collapsible SettingsPage on SidebarShell`。

---

## 阶段 5：壳层接管、双栏共存与逐表面键盘焦点路由

**目标**：把独立运行态的设置入口全部切到 `Controls::leftSidebar`，打通双栏共存、热更新边距、启动器跳转衔接与多表面键盘焦点路由。

1. **`native/controls.{h,cpp}`**
   - 新增 `std::unique_ptr<LeftSidebar> leftSidebar` 与 `wl_surface *focusedSurface = nullptr`。
   - 新增 `openLeftSidebar(page, targetRow, output)`、`closeLeftSidebar(immediate)`、`setSidebarInsets(top, bottom)`、`preferencesChanged()`、`setKeyboardFocus(wl_surface *, bool)`、`isLeftSidebarOpenOn(output)`。
   - 宽度共存仲裁：`outputWidth >= 1140px` 允许双栏同开；更窄输出打开一侧时关闭另一侧。
   - 更新 `pointer`、`keyboard`（按 `focusedSurface` 精准路由，禁止双栏抢键）、`tick`、`due`、`refresh`、`outputRemoved`、`isOpenOn`、`dismiss`、`dismissForOverlay`，以及左侧通知提示防遮挡逻辑。
2. **`native/panel.{h,cpp}` 与 `native/main.cpp`**
   - `Panel` 新增 `std::function<void(int)> onOpenSettingsRow`：独立模式下，启动器命中 `pref:<row>` 或按 `Ctrl+,` 调用该回调而非嵌入 `PreferencesPage`；托管模式（`index.managed`）保持旧行为不变。
   - `main.cpp`：
     - `wayland.setKeyboardFocusCallback` 同时同步 `panel` 与 `barHost->controls.setKeyboardFocus(s, entered)`；
     - `togglePreferences`（顶栏设置按钮、右键「壳层设置」、IPC `settings.toggle` / `native.preferences`）改切 `controls.openLeftSidebar("settings", -1, targetOutput)`；
     - `reloadStandalone` 同步调用 `controls.setSidebarInsets(barHost->topInset(), barHost->bottomInset())`、`controls.preferencesChanged()`，并在壁纸变更且 `leftSidebar` 打开时调用 `palettes->requestPreviews(...)`；
     - `onPreferencesOpened` / `onConfigChanged` / `onGeocodeCity` 接入 `Controls` / `LeftSidebar`。
3. **验证与提交**
   - `meson compile` 全量零警告通过；检查 `--managed-launcher` 编译与初始化路径未被破坏。提交 `feat(shell): wire LeftSidebar into Controls, focus routing, and launcher handoff`。

---

## 阶段 6：全量编译、逻辑测试与隔离 Niri 视觉/交互验收

1. **构建与单测**
   - `JOBS=4 native/build.sh third_party/noctalia /tmp/afloat-sidebar-stage` 编齐 4 个二进制且 0 error / 0 warning。
   - 运行阶段 1 单元测试（`-Werror`）。
2. **隔离 Niri 实机验收（`scripts/isolated-session.sh` + `scripts/isolated-niri-run.sh --command`）**
   - 使用临时 `AFLOAT_STATE_DIR`，不改动宿主真实配置/网络/电源。
   - 覆盖暗色 `1.0x`、浅色 `1.0x`、暗色分数缩放 `1.25x`：
     - `niri msg -j layers` 核对 `afloat-left-sidebar` 与 `afloat-notification-center` 同时映射、动态输入区不阻塞桌面、窄屏互斥。
     - 左侧栏：一级「设置」+ 6 二级子项、分类折叠/展开与重启持久化、拖拽重排、`N 项已改` 表头、行内下拉展开不裁切、月牙按钮无裁切、实时改顶栏高度/位置热更新两侧栏边距、启动器搜设置跳转关闭启动器并闪烁目标行。
     - 右侧栏：`52px` 顶部搜索、聚焦/输入 `30px` 范围条与计数、`全部` 跨页搜索 + 点击跳页定位（含跨日日程与延迟音频）+「前往 →」、6 页各自单页原地过滤 + 临时展开/清空恢复、`Esc` 7 级退栈、重开/双栏同开 IME 焦点无丢失、通知抛飞与子抽屉无回归。
   - 逐项核对并勾选 `.specs/unified-sidebar-search.md` 的 `AC-01`..`AC-10`。
