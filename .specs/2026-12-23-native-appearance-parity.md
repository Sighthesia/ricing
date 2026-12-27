# 交接文档：Native 独立设置面板「外观页」完整补齐

- 时间：2026-12-23
- 开发工作树：`/home/Sighthesia/0_Files/Projects/Quickshell/afloat/.agent-workflow/tasks/native-migration/source`
  - 分支：`feat/native-release`，HEAD：`099cd921`（工作树干净）
- Noctalia v5.7.0 上游源码（`e0a4374110154eda3c0d012f70a4e375f0f33a27`）：`/home/Sighthesia/0_Files/Projects/Quickshell/afloat/.agent-workflow/tasks/native-launcher/deps/noctalia`
- 增量构建目录：`/home/Sighthesia/0_Files/Projects/Quickshell/afloat/.agent-workflow/tasks/native-migration/neon-build`（`src` 已软链至 `source/native`，改完可直接 `meson compile -C .../neon-build/build -j 8`）
- 当前已部署发行包：`~/.local/share/afloat/current -> releases/099cd921-2d378a76`
- 隔离验收参考脚本：`/home/Sighthesia/.gemini/antigravity-cli/brain/1ea0adcb-3f8a-41c5-b8fb-147e8e2d1148/scratch/verify_prefs.py`

---

## 1. 任务目标与范围边界

将独立 Native 设置面板的 **「外观」页（group 0）** 补齐至与 QuickShell（`modules/lazerbar/LazerSettingsAppearance.qml`、`ThemeSchemePicker.qml`、`PresetSchemePicker.qml`）功能与视觉对等：

1. **补齐两套 4 列可视化色板卡片网格**：
   - **动态主题模板卡片网格**（`appearance.themeScheme`）：8 套壁纸取色方案（`tonal-spot` / `content` / `fruit-salad` / `rainbow` / `monochrome` / `vibrant` / `faithful` / `muted`），含后台预览提取管线、`theme-previews.json` 缓存与切方案秒切命中、提取中旋转指示块。
   - **静态配色方案卡片网格**（`appearance.presetScheme`）：自动扫描内置 `Assets/ColorScheme/<Name>/<Name>.json`（当前 9 套：`Ayu`, `Catppuccin`, `Dracula`, `Eldritch`, `Gruvbox`, `Kanagawa`, `Nord`, `Rosepine`, `Tokyo-Night`）+ 用户目录 `~/.config/afloat/colorschemes/<Name>/<Name>.json`，支持 5 色块实时预览。
2. **补齐独立模式文本框编辑与校验闭环**（`kind == "text"`）：支持回车 / 失焦提交、Escape 回弹、月牙按钮恢复默认。
3. **补齐所有在原生壳层真实生效的外观设置项**（共 21 个控件/网格块，见第 2 节清单），包含顶栏普通字体/字号消费端、自动切换模式（时间 / 位置 / 系统）、日出日落时间、城市地理编码与经纬度、系统/应用主题同步与透明终端清晰字开关、屏幕圆角半径联动禁用。
4. **明确排除项（不做假开关）**：以下 6 组依赖 QuickShell 独有窗口/shader/多语言表，当前原生渲染管线尚无实现，**本轮不上架空壳控件**：
   - `language`（原生文案尚未国际化）
   - `lockClockAutoPlacement`（原生 `lock.cpp` 尚未接 OpenCV 空白排版）
   - `enableBlur` / `blurSurfaceOpacity`（依赖 Niri blur 片段写入）
   - `overviewBackground*` 4 项（依赖独立 Overview 窗口）
   - `glassHighlightIntensity` / `glassGlowIntensity` / `glassThemeAdaptive`（液态玻璃 shader）
   - `ripplePulseEnabled`（通知/顶栏光环波纹层）

---

## 2. 外观页（group 0）完整项清单（按 UI 排列顺序）

所有默认值严格对齐 `services/SettingsService.qml:29-80`，文案严格对齐 `services/i18n/Strings.js:322-412`。

| # | `key` | `path` | `kind` | 显示标题 / 默认值 / 取值范围 | 禁用条件与页脚提示 / 生效链路 |
| :-: | :--- | :--- | :--- | :--- | :--- |
| 1 | `fontDefault` | `appearance.fontDefault` | `choice` | 普通字体 / `""`（跟随系统） / `fc-list` 异步全字体列表 | 异步扫描前保留 `[跟随系统]` + 当前已存字体；**需在 `bar_state` + `bar.cpp` 接上顶栏 UI 字体消费** |
| 2 | `fontFixed` | `appearance.fontFixed` | `choice` | 等宽字体 / `""`（跟随系统） / `fc-list :mono` 异步列表 | `bar_state.cpp:91` + `bar.cpp` 已消费 |
| 3 | `fontDefaultScale` | `appearance.fontDefaultScale` | `slider` | 普通字号 / `1.0` / `80%..max%` 步长 `5%`（factor 100） | 上限 `max = max(100, round(min(1.6, max(0.8, (bar.height - 6) / 34.8)) * 100))`；**需在 `bar_state` + `bar.cpp` 接上顶栏 UI 字号缩放** |
| 4 | `fontFixedScale` | `appearance.fontFixedScale` | `slider` | 等宽字号 / `1.0` / `80%..max%` 步长 `5%`（factor 100） | 同上公式；`bar_state.cpp:99` + `bar.cpp` 已消费 |
| 5 | `wallpaperPath` | `appearance.wallpaperPath` | `text` | 壁纸路径 / `""` / placeholder `文件路径` | 空串允许（恢复默认）；非空支持 `~` 展开且须 `is_regular_file`，非法回弹原值；变更后 `WallpaperSurface` 换图 + `PaletteService` 重提配色与预览 |
| 6 | `wallpaperMode` | `appearance.wallpaperMode` | `choice` | 壁纸显示 / `"crop"` / `crop`(裁剪填充), `fit`(完整显示), `stretch`(拉伸), `tile`(平铺), `center`(居中) | 已有，对齐中文标签 |
| 7 | `colorScheme` | `appearance.colorScheme` | `choice` | 配色方案 / `"auto"` / `auto`(自动), `dark`(深色), `light`(浅色) | 已有；切换时两套色板卡片色条必须即时切换 `dark`/`light` 预览 |
| 8 | `colorSchemeAutoMode` | `appearance.colorSchemeAutoMode` | `choice` | 自动模式 / `"time"` / `time`(跟随时间), `location`(跟随位置), `system`(跟随系统) | `colorScheme != "auto"` 时禁用，页脚：`配色方案选「自动」后可用`；`theme_schedule.cpp` 已消费 |
| 9 | `autoSunrise` | `appearance.autoSunrise` | `text` | 日出时间 / `"06:30"` / placeholder `"06:30"` | 仅 `auto && time` 启用；`auto && location` 页脚显示 `按位置算出 HH:MM～HH:MM`（无效坐标时 `填写经纬度或解析城市后自动计算`）；其余显示 `自动模式选「跟随时间」后可用`。提交归一化 `HH:MM`（如 `6:5 -> 06:05`） |
| 10 | `autoSunset` | `appearance.autoSunset` | `text` | 日落时间 / `"18:30"` / placeholder `"18:30"` | 同 `autoSunrise` |
| 11 | `autoCity` | `appearance.autoCity` | `text` | 城市 / `""` / placeholder `上海` | 仅 `auto && location` 启用，否则页脚 `自动模式选「跟随位置」后可用`；若地理编码报错则页脚优先显示内联错误文本。提交后写 `autoCity` 并异步调 Open-Meteo 地理编码写回 `autoLatitude`/`autoLongitude`（空串清空城市与错误） |
| 12 | `autoLatitude` | `appearance.autoLatitude` | `text` | 纬度 / `""` / placeholder `"31.23"` | 仅 `auto && location` 启用，否则页脚 `自动模式选「跟随位置」后可用`；提交用 `validLatitude()`（`-90..90`）校验 |
| 13 | `autoLongitude` | `appearance.autoLongitude` | `text` | 经度 / `""` / placeholder `"121.47"` | 仅 `auto && location` 启用，否则页脚 `自动模式选「跟随位置」后可用`；提交用 `validLongitude()`（`-180..180`）校验 |
| 14 | `themeScheme` | `appearance.themeScheme` | `cards` | 主题模板 / `"tonal-spot"` / 8 张动态卡片（4 色条） | `themeAdaptation == false` 时卡片网格 `opacity = 0.55` 并显示副标题 `开启「壁纸主题色」后生效`（仍可点击写入 `themeScheme`） |
| 15 | `panelOpacity` | `appearance.panelOpacity` | `slider` | 面板不透明度 / `0.9` / `35%..100%` 步长 `5%` | 已有 |
| 16 | `screenRoundedCorners` | `appearance.screenRoundedCorners` | `toggle` | 屏幕伪圆角 / `true` | 已有 |
| 17 | `screenCornerRadius` | `appearance.screenCornerRadius` | `slider` | 屏幕圆角半径 / `16` / `0..32` 步长 `1` | **补齐联动禁用**：`screenRoundedCorners == false` 时禁用，页脚 `开启「屏幕伪圆角」后可用` |
| 18 | `themeAdaptation` | `appearance.themeAdaptation` | `toggle` | 壁纸主题色 / `true` | 已有，对齐文案 |
| 19 | `presetScheme` | `appearance.presetScheme` | `cards` | 配色方案 / `""` / 扫描内置 + 用户目录全部预设（5 色条） | `themeAdaptation == true` 时卡片网格 `opacity = 0.55` 并显示副标题 `关闭「壁纸主题色」后生效`（仍可点击写入 `presetScheme`） |
| 20 | `syncSystemTheme` | `appearance.syncSystemTheme` | `toggle` | 同步系统亮暗 / `true` | `app_theme.cpp` + `bar_state.cpp` + `main.cpp` 已完全消费 |
| 21 | `syncAppThemes` | `appearance.syncAppThemes` | `toggle` | 同步应用主题 / `false` | 同上，已完全消费 |
| 22 | `terminalClearText` | `appearance.terminalClearText` | `toggle` | 透明终端清晰字 / `true` | 同上，已完全消费 |
| 23 | `flashGlowEnabled` | `appearance.flashGlowEnabled` | `toggle` | 闪烁光晕 / `true` | 已有 |

---

## 3. 视觉与交互精确规格（严守 `lazer-ui-style` + QML 源码）

参考权威源码：`ThemeSchemePicker.qml`、`PresetSchemePicker.qml`、`LazerSettingsTextField.qml`、`.agents/skills/lazer-ui-style/SKILL.md`。

### 3.1 色板卡片网格（`kind == "cards"`）
- **外层容器**：宽 `w - 44`（与普通 row card 同宽，左 `x = 8` 位于 `row.root`），圆角 `6px`，底色 `look.face`（`settingsCard`）。
- **标题区**：
  - 主标题：`x = 12, y = 10`，`11px` `look.muted`（`主题模板` / `配色方案`）。
  - 禁用说明副标题：`x = 12`，紧跟主标题下方 `+2px`，`10px` `withAlpha(look.muted, 0.85f)`；激活态时为空（仍保持紧凑间距或隐藏，总顶距与 QML 一致：主标题 ~14px + 2px + 副标题高度 + `6px` 到网格顶部）。
- **4 列网格**：
  - 左右内边距 `12px`，`gridW = cardContainerW - 24`（即 `w - 68`）。
  - `columns = 4`，`columnSpacing = 6`，`rowSpacing = 6`。
  - 单卡宽 `cardW = (gridW - 18) / 4.f`，单卡高 `cardH = 64.f`。
  - 容器总高 `gridY + rowsCount * 64 + max(0, rowsCount - 1) * 6 + 12`（底部 `12px` padding；外层行间距仍由 `arrange()` 的 `+8` 提供）。
  - 网格整体 `opacity`：激活态 `1.0`，非激活态 `0.55`（`fast` 100ms 过渡）。
- **单张卡片**：
  - 表面圆角 `4px`（`settingsControlRadius`），静态底色 `look.face`，hover 底色 `look.hoverFill`（`fast` 100ms OutQuint 过渡；**hover 不画描边、不缩放**）。
  - 选中框：`1.5px` `look.accent`（未选中 `0px`）。
  - 色条区：`x = 5, y = 5, w = cardW - 10, h = 30`，圆角 `3px`，`setClipChildren(true)`，底色 `card.surface`（无数据时用 `sectionColor`）。内部并排等宽色块：
    - 动态主题卡（4 块，每块 `stripW / 4`）：`primary`、`tertiary`、`surface_container_high`、`outline`（无数据时用 `off`）。
    - 静态预设卡（5 块，每块 `stripW / 5`）：`primary`、`tertiary`、`primary_container`、`surface_container_high`、`outline`。
  - 标签文字：`10px` 水平居中，底距 `4px`（`centerY = cardH - 10`），选中态 `look.accent`，未选态 `look.ink`，支持 `maxWidth = cardW - 6`。
  - 点击反馈：每张卡挂载 `Pulse`（`ClickFlash`，圆角 `4px`，受 `look.reduce` 门控）。
  - 提取中态（仅动态主题卡缓存未命中且 `card.busy == true`）：卡片 `opacity = 0.55`，色条正中央 `12×12` `look.accent` 实心方块旋转（`setTransformOrigin(6, 6)`，`setRotation(angle)`，周期 `960ms` 无限循环；`look.reduce` 时静止不转）。
- **搜索过滤**：
  - 搜索 `主题` / `theme` / `scheme` / 任一方案名（如 `vibrant` / `鲜活`）命中 `themeScheme` 整块；
  - 搜索 `配色` / `preset` / 任一预设名（如 `catppuccin` / `nord` / `tokyo`）命中 `presetScheme` 整块。
- **动态卡片固定顺序与中文名**：
  1. `tonal-spot` → `色调`
  2. `content` → `原色`
  3. `fruit-salad` → `果盘`
  4. `rainbow` → `彩虹`
  5. `monochrome` → `单色`
  6. `vibrant` → `鲜活`
  7. `faithful` → `忠实`
  8. `muted` → `柔和`
- **静态预设显示名规则**（对齐 `ColorSchemeService.qml:25-30`）：
  - `Tokyo-Night` → `Tokyo Night`
  - `Rosepine` → `Rose Pine`
  - 其余直接使用目录/文件名，按显示名不区分大小写升序排序；`Assets/ColorScheme` 先扫，`~/.config/afloat/colorschemes` 后扫去重。

### 3.2 文本框行（`kind == "text"`）
- 聚焦时外框 `2px look.accent`，失焦时 `1px look.hoverWash`（`LazerSettingsTextField.qml:127-130`）。
- 失焦（点击其他行/搜索框/面板外）和按 `Enter` 均走 **提交**（`endEdit(true)`），按 `Escape` 走 **取消回弹**（`endEdit(false)`）。
- 禁用时 `card` 透明度 `0.3`，页脚提示画在 `row.root` 上保持满透明度可读（已由 Step 2 实现）。
- 偏离默认值时显示右侧月牙重置条，点击重置恢复默认文本并立即保存刷新。

---

## 4. 核心架构设计与必避技术陷阱

### 4.1 `apps.h` / `apps.cpp` 数据模型与校验扩展（必避 Trap 1）
当前 `AppIndex::setPreferences`（`native/apps.cpp:427-526`）有以下严格约束，**必须同步修改，否则增量刷新静默返回 `false`**：
1. `rows.size()`、每行 `key`/`kind`/`group` 在 `revision > 0` 后不可变 → **每个卡片网格只占 1 行（`kind = "cards"`）**，不要展开成多行！
2. 新增数据结构到 `AppIndex::Preference`（`native/apps.h:35-45`）：
   ```cpp
   struct Card {
       std::string id, label;
       std::array<float, 4> surface{};
       std::vector<std::array<float, 4>> swatches; // 4 or 5 RGBA colors
       bool hasPalette = false;
       bool busy = false;
   };
   std::vector<Card> cards;
   bool cardsActive = true;
   std::string cardsBlockedNote;
   std::string defaultText; // standalone text row reset value
   ```
3. `apps.cpp:490-518` 更新点：
   - `f.kind == "cards"` 允许通过校验；解析可选字段 `cards`、`cardsActive`、`cardsBlockedNote`；当 `cards` 列表为空（如预设目录为空）时允许 `labels.empty()` 且 `value = -1`（注意 `f.value` 允许 `-1` 表示未选中任何预设）。
   - `f.kind == "text"` 在 standalone 模式下，允许带 `path` 而 **不强制** `json.size() == labels.size()` 或 `<= 96` 字节限制（直接从 `item["defaultText"]` 取默认值用于 reset，提交时用 `nlohmann::json(text).dump()` 写入 `ConfigStore::set`，支持任意长度文件路径）。
   - 字体 `choice` 行可能包含长字体族名，把 `apps.cpp:498` 单条 `json` 长度上限从 `96` 放宽到 `256`。
   - `apps.cpp:515` 判断 `changedAt` 不变时，把 `cards`、`cardsActive`、`cardsBlockedNote`、`note` 的变化也纳入比较（或新增 `cardsEqual` 比较），确保预览就绪后 UI 能感知更新。

### 4.2 `PaletteService` 8 方案预览管线与缓存命中（`native/palette.h` & `palette.cpp`）
- 新增独立预览缓存路径：`PaletteService::previewsPath()` → `~/.cache/afloat-native/theme-previews.json`。
- 新增接口：
  - `void requestPreviews(const std::string &wallpaperPath);`（幂等：当前路径已有缓存或正在提取则跳过；路径变更时重新提取）。
  - `const nlohmann::json &previews() const;`（主线程可读，按 `scheme -> dark/light -> token` 读取，或直接解析成 `unordered_map<string, pair<NativePalette, NativePalette>>` 更快且无重复解析！**推荐解析成 `struct PreviewPair { NativePalette dark, light; bool hasDark = false, hasLight = false; };`**）。
  - `std::string busyScheme() const;`（仅在主提取线程因缓存未命中正在跑 `template-processor.py` 时返回对应 scheme 名，空闲返回 `""`）。
  - `bool drain()` 在预览完成或主提取完成时均返回 `true`（也可拆出 `bool previewsReady` 输出参数，通知主循环只刷新设置页而不必重绘整套壁纸）。
- **预览工作线程**（独立于主提取线程或同工作线程低优先级执行，**禁止阻塞主线程**）：
  - 若 `theme-previews.json` 已存在且 `source.path == wallpaperPath` 且 `source.mtime`/`size` 匹配（`stat()`），直接加载返回，0 秒出图。
  - 否则对 8 个 scheme 并行启动（或 4 并发）`nice -n 19 python3 -B <root>/scripts/theming/template-processor.py <wallpaperPath> --both --scheme-type <scheme> -o <tmp_dir>/<scheme>.json`（注意：**必须 `-B`**，严禁向只读发布包写入 `__pycache__`！），收集结果后在 C++ 端直接合成为 `{"source": {"path": ..., "mtime": ..., "size": ...}, "tonal-spot": {"dark": ..., "light": ...}, ...}`，临时文件 + `rename` 原子写入 `~/.cache/afloat-native/theme-previews.json`，再写 `wakeFd` 通知主循环。
- **点击动态主题秒切优化**：
  - `startStandalone()` 切 `themeScheme` 时，如果内存已有匹配当前 `wallpaperPath` 的预览 `PreviewPair`，直接应用该调色板并原子写出 `PaletteService::cachePath()`（含 `source.path`/`source.scheme` 供 `apply_app_themes.py` 消费），**无需等 1.6s Python 重提**；未命中时走原异步提取并把 `busyScheme_` 设为当前 scheme 驱动卡片旋转方块。

### 4.3 异步服务（绝不阻塞 Wayland 主循环）
新建轻量模块（如 `native/appearance_sources.h/.cpp` 并加入 `native/meson.build`）：
1. **字体目录扫描（`FontCatalog`）**：
   - `ensureLoaded()` 仅在首次打开设置面板时启动一次后台 `std::jthread`，分别运行 `fc-list --format=%{family}\n` 与 `fc-list :mono --format=%{family}\n`（使用 `g_spawn_sync` + `argv` 数组，不走 shell），按逗号拆分 family、trim、去重、按小写排序，写 `eventfd` 唤醒主循环。
   - 暴露 `fd()`、`drain()`、`allFonts()`、`monoFonts()`、`loaded()`。
2. **预设色板缓存（`PresetCatalog`）**：
   - 扫描 `resources::root() / "Assets/ColorScheme"` 与 `~/.config/afloat/colorschemes`，读取每个 `<Name>/<Name>.json` 并用已有 `parsePaletteDoc()` 解析出 `dark`/`light` 两套 `NativePalette`。仅 9–15 个小 JSON（每个 ~1KB），首次打开设置时扫描一次（~1ms）即可缓存，并可暴露给 `standalone_prefs.cpp`。
3. **城市地理编码（`LocationGeocoder`）**：
   - 接收城市名，后台 `std::jthread` 用 `curl -fsSL --max-time 12`（argv 数组传 URL，URL 由 `g_uri_escape_string` 编码，不拼 shell！）请求 `https://geocoding-api.open-meteo.com/v1/search?name=<encoded>&count=1&language=zh&format=json`。
   - 解析 `results[0].latitude` / `longitude`，用 `validLatitude`/`validLongitude` 校验后格式化 `%.4f`，通过 `eventfd` 回传主循环；主循环写入 `appearance.autoLatitude` / `appearance.autoLongitude` 并触发 `reloadStandalone()`。
   - 失败时记录内联错误信息（如 `未找到城市：xxx` / `地理编码请求失败`），仅显示在 `autoCity` 行页脚，不发桌面通知。

### 4.4 `bar_state.h/.cpp` & `bar.cpp` 顶栏普通字体消费闭环
- `BarSettings`（`native/bar_state.h:29-30`）新增：
  ```cpp
  std::string uiFontFamily; // 空串表示跟随系统默认
  float uiFontScale = 1.f;
  ```
- `bar_state.cpp` 投影 `appearance.fontDefault` 和 `appearance.fontDefaultScale`（复用已有上限公式 `clamp(scale, 0.8f, max(0.8f, min(1.6f, (height - 6) / 34.8f)))`）。
- `bar.cpp` 中：
  - `BarHost::applyStandalone` / `reconfigure` 把 `uiFontFamily` 和 `uiFontScale` 纳入 `visualChanged` 判断；
  - 顶栏非等宽文字（`active-window` 标题/副标题、`media` 歌词/歌名/歌手、`workspaces` 编号等）按 `round(baseSize * config.uiFontScale)` 计算字号，且 `!config.uiFontFamily.empty()` 时调用 `label->setFontFamily(config.uiFontFamily)`。

### 4.5 `preferences.cpp` 渲染与交互接线
1. **卡片网格渲染**（`mountRow` / `arrange` / `drawRow` / `hit` / `pointer`）：
   - 在 `Row` 内增加 `vector<CardNode> cards`（动态按 `f.cards.size()` 扩容，包含 `surface`、`strip`、`array<Box*, 5> swatches`、`busyBox`、`nameLabel`、`Pulse flash`、`Tween hover`、`Tween border`、`Tween dim`），避免每帧重建节点。
   - `Part::CardItem`（可携带 `rowId` + `cardIdx`，扩充 `Hit` 增加 `int sub = -1`）。
   - 点击卡片项：`card.flash.restart(look.reduce)`，调用 `commit(rowId, cardIdx)` 写入 `f.path` + `f.json[cardIdx]`（注意：即使 `!f.cardsActive` 也允许点击选中方案，与 QML `ThemeSchemePicker`/`PresetSchemePicker` 一致！因此 `hit()` 对 `kind == "cards"` 用 `f.enabled` 而非 `f.cardsActive` 门控）。
   - `arrange()` 中 `cards` 行高度 = 标题带高度 + `rowsCount * 64 + max(0, rowsCount - 1) * 6 + 12`。
2. **Standalone `text` 提交与重置**：
   - `Panel` 新增回调 `std::function<void(const std::string &city)> onGeocodeCity;` 和 `std::function<void()> onPreferencesOpened;`（在 `PreferencesPage::show()` 中当 `!managed` 时触发 `onPreferencesOpened`，启动懒加载字体 + 壁纸预览）。
   - `endEdit(bool commitText)` 在 `!managed` 分支按 `f.key` 校验、归一化、`ConfigStore::set("settings", f.path, Json(next).dump())` 并调 `panel.onConfigChanged()`；若是 `autoCity` 额外调用 `panel.onGeocodeCity(next)`。
   - `commit(i, -1)` 支持 `f.kind == "text"` 重置为 `f.defaultText`（若 `autoCity` 重置为空串，同时清空地理编码错误）。
   - 文本框失焦（点击空白、切行、点搜索框）改为 `endEdit(true)`（仅 `Escape` 走 `endEdit(false)`）。
3. **不破坏 managed 模式**：
   - `managed == true` 时原有 `printf("adjust:...")` / `printf("edit:...")` / `prefs:fonts` 协议路径保持 100% 兼容不变。

### 4.6 `main.cpp` 主循环接线
- 实例化 `FontCatalog`、`PresetCatalog`、`LocationGeocoder`，把 `FontCatalog::fd()` 和 `LocationGeocoder::fd()` 加入 `poll(fds)`。
- 收到 `panel->onPreferencesOpened` 时触发 `fontCatalog.ensureLoaded()` 与 `palettes->requestPreviews(wallpaperConfig.path)`。
- `reloadStandalone()` 当 `wallpaperPath` 变更时，如果设置面板正打开，同步调用 `palettes->requestPreviews(wallpaperConfig.path)`；且刷新 `standalone_prefs` 时传入新增的只读上下文结构体（含 `palette`、`previews`、`busyScheme`、`presets`、`fonts`、`locationError`、`effectiveSunrise`/`effectiveSunset`/`coordsValid`）。
- 任意异步源 `drain()` 返回变化时，若 `!managed && barHost` 立刻调用 `refreshStandalonePreferences(...)` + `if (panel) panel->preferencesChanged()`。

---

## 5. 可验证验收清单（AC）

- **AC-01 编译零错误**：`meson compile -C .../neon-build/build -j 8` 编译通过，无新增告警阻塞。
- **AC-02 外观页完整呈现**：隔离 Niri 打开独立设置面板，外观页包含全部 23 项（含 8 张动态主题卡片 4×2 网格 + 9 张内置静态配色卡片 4 列网格），无重叠、无裁切、大表面保持直角、圆角符合 `lazer-ui-style`。
- **AC-03 动态主题卡片预览与秒切**：打开设置后自动在 `~/.cache/afloat-native/theme-previews.json` 生成 8 方案预览；每张卡显示 4 色条且随深浅色切换实时翻转；点击非当前方案（如 `vibrant`）后 `settings.json` 更新、面板与顶栏主色立即变化且选中框/闪光正确。
- **AC-04 静态预设卡片与互斥说明**：`themeAdaptation=true` 时预设网格呈 0.55 半透明并显示「关闭『壁纸主题色』后生效」；关闭「壁纸主题色」后动态网格变 0.55 半透明并显示「开启『壁纸主题色』后生效」，预设网格恢复 1.0 清晰，点击 `Catppuccin` 或 `Nord` 立即按该预设色板重绘整套界面。
- **AC-05 文本框编辑、校验与复位**：
  - 修改 `wallpaperPath` 为另一张真实 PNG → 提交后壁纸与 `settings.json` 更新，预览自动重算；输入不存在路径 → 自动回弹原值不破坏配置。
  - `colorScheme=auto` + `autoMode=time` 下编辑 `autoSunrise` 输入 `6:5` → 归一化为 `06:05` 写盘；输入 `99:99` → 回弹；点击月牙复位 → 恢复 `06:30`。
  - 切到 `autoMode=location` → `autoSunrise`/`autoSunset` 变禁用且页脚实时显示由经纬度算出的 `按位置算出 HH:MM～HH:MM`；编辑 `autoLatitude`/`autoLongitude` 校验范围生效（非法回弹，合法即时更新日出日落时间）。
- **AC-06 字体与字号闭环**：展开普通字体/等宽字体下拉框能看到异步扫描出的系统字体列表（含「跟随系统」），选择字体与拖动普通/等宽字号滑块后写入 `settings.json` 且顶栏即时生效，上限随顶栏高度变化。
- **AC-07 联动禁用与主题同步开关**：关闭「屏幕伪圆角」时「屏幕圆角半径」变为禁用并显示卡内页脚提示；「同步系统亮暗」「同步应用主题」「透明终端清晰字」三开关读写 `settings.json` 并驱动 `AppThemeService`。
- **AC-08 搜索与清理**：搜索 `Catppuccin` / `鲜活` / `日出` / `字体` 可精准过滤到对应卡片网格或行；清空搜索恢复完整列表。
- **AC-09 隔离沙箱实拍复验**：扩展 `verify_prefs.py` 在隔离 Niri 中拍齐以下场景并人工逐帧检视高分辨率截图：
  1. 外观页顶部（字体/字号/壁纸/配色/自动模式/日出日落/经纬度）
  2. 动态 8 方案卡片网格（深色 + 浅色 + 点击切换后新配色）
  3. 静态 9 预设卡片网格（激活态 + 切换预设后新配色）
  4. 文本框编辑/禁用页脚提示/搜索过滤卡片网格
  - 且验证右侧桌面无全屏黑幕（`max_diff == 0`）、`shell.log` 无崩溃/异常错误、无 `__pycache__` 写入发布包。
- **AC-10 打包发布与部署门禁**：
  - 在 `source` 工作树按功能做英文 Conventional Commits，确认工作树干净；
  - 执行打包与部署（不触碰用户 live 进程）：
    ```bash
    JOBS=8 python3 native/release.py \
      /home/Sighthesia/0_Files/Projects/Quickshell/afloat/.agent-workflow/tasks/native-launcher/deps/noctalia \
      /home/Sighthesia/0_Files/Projects/Quickshell/afloat/.agent-workflow/tasks/native-migration/neon-build \
      /tmp/afloat-release-appearance
    python3 native/deploy.py --root ~/.local/share/afloat install /tmp/afloat-release-appearance
    python3 native/deploy.py --root ~/.local/share/afloat probe
    (cd ~/.local/share/afloat/current && sha256sum -c SHA256SUMS --quiet)
    ```
  - 清理 `/tmp/afloat-release-appearance`，汇报成果并给用户单行 `fish` 重启命令实机验收。

---

## 6. 红线纪律（交接必守）

1. **绝不干扰用户 live 桌面会话**：禁止杀掉/重启当前正在运行的 `afloat-native`，禁止在 live display 上启动第二个实例；全部运行验证在 `./scripts/isolated-session.sh ./scripts/isolated-niri-run.sh --command ...` 中完成，且脚本内 `os.environ.pop("XDG_SESSION_ID", None)` 避免触发锁屏。
2. **禁止自行新增自动化测试框架/测试套件**（遵守仓库 `AGENTS.md`）。
3. **禁止在 Wayland 主线程做阻塞操作**（`fc-list`、`template-processor.py`、Open-Meteo HTTP 全部走后台线程 + `eventfd`）。
4. **Python 子进程必须加 `-B` 或 `PYTHONDONTWRITEBYTECODE=1`**，严禁污染不可变 release 目录。
5. **保持 `managed` 模式协议兼容**：不要破坏 `prefs:2`、`adjust:`、`edit:` 的 stdin/stdout 契约。
