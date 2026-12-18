# 区域 1 续 · 原生壁纸取色与主题同步（AC-14 取色前半）

> **状态**：已实现并验收，证据见 [`docs/native-launcher/wallpaper/color.md`](../docs/native-launcher/wallpaper/color.md)（C1–C5 通过：独立双壁纸/亮暗/减弱/不适配/Nord 预设/缓存/缺失回退、托管真实 Quick 宿主与热更新、旧版 `1a72bba6` 兼容）。用壁纸提取的 Material 调色板取代 native 的固定地板回退色，并让 native 自身表面在无宿主（独立 `--shell`）与托管模式下都获得与 Quick `ColorService` / `Color` / `LazerTheme` 同源的动态配色：壁纸地板 `mSurface`、顶栏 `mSurface` 背景/前景、弹层与启动器的 `Look` 令牌。不包含外部应用主题同步（Muse/终端模板）、Niri 配色/热键、明暗日照以外的时间表、`colors.json` 预览方案批处理、日志/锁屏主题。

## 1. 对照契约（Quick `ColorService.qml` / `Color.qml` / `LazerTheme.qml` / `WallpaperBackground.qml` / `scripts/theming/template-processor.py`）

| 项目 | Quick 行为 | Native 对应 |
| --- | --- | --- |
| 调色板来源 | `ColorService` 后台 `nice -n 19 python3 scripts/theming/template-processor.py "<wallpaper>" --both --scheme-type <scheme> -o "<cacheDir>/colors.json"`；`colors.json` 含 `dark`/`light` 两套 18 令牌 + `source{path,mtime,size,scheme}`；同 `source.path+scheme` 缓存命中跳过；500ms debounce；失败/缺失用默认暗色调色板 | `native/palette.{h,cpp}`：独立 `--shell` 后台线程（`eventfd` + `std::jthread` + 不可变快照 + `drain()`）调用同一 `template-processor.py`（bundled `scripts/theming/`），写 natives 私有缓存 `$XDG_CACHE_HOME/afloat-native/colors.json`（不写 Quick 缓存，无双向监听）；同样校验 `source.path+scheme` 缓存命中；`g_spawn_sync` 在 worker 线程、`nice -n 19`、失败回退默认/保留旧调色板；500ms debounce 由 `TimerManager` 在主线程合并请求，新请求覆盖旧请求（结果按代号丢弃） |
| 宿主模式 | Quick `Color` 读 `colors.json`（或 preset），`shell.qml` `look:` 下发 20 个派生角色；`WallpaperBackground` 地板直接读 `Color.mSurface` | 托管 `--managed-shell` 作为 `palette:1` 能力（`mounted` 后输出，仅 shell）订阅：`NativeBridge.qml` 在 `paletteRequested` 后合并发布当前生效 `Color` 的 18 令牌 + `light`/`adapt` 标志；native 解析后更新地板/全局调色板。旧宿主不订阅（旧二进制不输出 `palette:1`，零发送/零 reject）；旧宿主下 native 启动时同步读一次 Quick `colors.json` 作为地板回退（只读、无副作用） |
| 调色板选择 | 主题模式 `themeAdaptation === false && presetScheme !== ""` 用预设方案文件（`<shellDir>/Assets/ColorScheme` 或 `~/.config/afloat/colorschemes`，同 `colors.json` 双模式 schema）；否则壁纸提取；`effectiveColorScheme` 选 `light`/`dark` 半边；`Color` 默认暗色调色板兜底 | 独立模式启动时读 `ConfigSnapshot` 的 `appearance.wallpaperPath / themeScheme / colorScheme / themeAdaptation / presetScheme`：`themeScheme` 归一到 `ColorService.schemeTypes`（非法 → `tonal-spot`）；`presetActive` 时读 preset JSON（bundle `root/Assets/ColorScheme/<name>/*.json` 或 `$HOME/.config/afloat/colorschemes/<name>/*.json`，读取与解析在 worker/启动前；缺失记录 `palette_preset_missing` 并回退默认）；否则按上面流程提取壁纸；`light` 沿用 `BarSettings::isLight` 时间表/固定值；托管模式 `light`/`adapt` 以 `palette:` 标志为准 |
| 调色板数据结构 | 18 令牌：`primary, on_primary, secondary, on_secondary, tertiary, on_tertiary, error, on_error, surface, on_surface, surface_variant, on_surface_variant, primary_container, surface_container_low, surface_container_high, surface_container_highest, outline, shadow`；缺失/透明字段回退 `Color.qml` 默认值（`#c8bfff, #2f1f7a, #c8c3dc, #312c47, #ecb8c8, #4a2532, #ffb4ab, #690005, #1c1b1f, #e6e1e5, #49454f, #cac4d0, #4a4277, #242228, #2f2c33, #3a373f, #938f99, #000000`） | `NativePalette` 同 18 字段（`Color` RGBA float），`defaults()` 同 Quick 默认；JSON 解析支持 `#rrggbb`/`#rrggbbaa`，逐字段缺失回退默认；`parseHost` 接受 `palette:<light><adapt><18×8 hex RGBA>`（纯 ASCII，146 字符）；`bridge.h` 64 KiB 桶加入 `palette:` |
| 壁纸地板 | `Rectangle { color: Color.mSurface }`，颜色变化 `Behavior` 100ms 线性 | `WallpaperConfig` 增加 `floorDark/floorLight`（默认仍为 `#1c1b1f`/`#F2F0F5` 回退）；`wallpaper.cpp` 地板取当前明暗对应色；调色板到达或明暗切换时目标色变化即触发同一 100ms 线性过渡（无需重新解码/揭示）；首帧在调色板就绪前仍绘回退地板 |
| 主题令牌派生 | `LazerTheme`：`adapt = themeAdaptation !== false \|\| presetScheme !== ""`；`bgDark/bgLight = adapt ? mSurface : 固定`；`textPrimary = adapt ? mOnSurface : #FFFFFF`；`textMuted = adapt ? mOnSurfaceVariant : #B8B4BC`；`iconInactive = adapt ? shade(mOnSurfaceVariant,.72) : #A0A0A0`；`accentColor = adapt ? mPrimary : #765BFF`；`osuPink = adapt ? mPrimary : #FF66AA`；`settingsSelected = shade(mPrimary,.40)`；`clickFlashWash = light ? accentColor : textPrimary`；`flashWash = !adapt ? textPrimary : light ? white : lighter(mPrimary,2.0)`；`glowFor(base,surface)`（glow 开关关闭返回透明；否则 light 混白 .95 / dark 混白 .65，再按 surface 混合 .92/.85）；曲面令牌：`overlayContentSurface = light ? mix(mSurface,white,.82) : darker(mSurface,1.02)`、`overlayHeaderSurface = light ? mix(mSurface,white,.26) : darker(mSurface,1.34)`、`settingsRail = light ? mix(mSurfaceContainerHighest,mSurface,.45) : darker(mSurface,1.15)`、`settingsCard = light ? mix(mSurfaceContainerLow,white,.20) : mSurfaceContainerLow`、`settingsCardHover = light ? settingsRail : mSurfaceContainerHigh`、`hoverFill = light ? lightHoverWash : #18FFFFFF`、`wavePalette` 由 `osuPink` 混白/黑 .30/.12/.25/.45 | 独立模式 `NativePalette::look(bool reduce, bool glow)` 按同公式生成完整 `lazer::Look`（20 槽 + curtains），设 `controls.hostLook`、`look`（供此后创建的 `Panel`）并在调色板/明暗变化时刷新顶栏与弹层；托管模式沿用宿主 `look:` 的 20 角色（同一套 LazerTheme 结果），`palette:` 额外提供 `mSurface` 地板与全局调色板 |
| 独立/托管表面配色 | Quick 顶栏背景 = `barSurface = light ? bgLight : bgDark`（adapt 时 mSurface）；文字/图标取 `textPrimary/textMuted` 等 | `BarScene`：`paletteValid && adapt` 时背景取 `palette.surface`（透明度仍 `config.opacity`），文字/次要文字取 `look.ink`/`look.muted`；否则保持既有固定明暗色（`#18171C/#F2F0F5`、亮 `#1D1B20/#625D70`、暗白/`muted`）；`Flyout` 面板/弹层 `paper = look.face`、`inkColor = look.ink`、`secondary = look.muted`、`accent = look.accent`（成员遮挡同名常量）、`selectedFill = look.selectedFill`、hover/loader 取 `look`；音乐覆盖层按自身规格用 `look.accent`/`look.muted` 与金色规则。Noctalia 全局 `setPalette` 同步 `primary/onPrimary/primaryContainer/secondary/onSecondary/tertiary/onTertiary/error/onError/surface/onSurface/onSurfaceVariant/surfaceContainerLow/High/Highest/outlineVariant/shadow` |
| 触发/时序 | `ColorService` 启动 900ms 后取色，受揭示/启动门控；`Color` ColorAnimation 300ms；`look:` 高亮 | 独立模式启动即入队（无 reveal 门控：提取在 worker 线程，不阻塞主循环；隔离会话可设 `AFLOAT_PALETTE_DELAY_MS` 覆盖 debounce 默认 500/启动 0）；调色板变化直接应用（地板 100ms 过渡，其它表面即时重绘）；托管 `palette:` 经 120ms QML 去抖合并 Color 300ms 过渡期间的中间值；不逐帧改表面尺寸/层/输入区 |

## 2. Native 设计

### 2.1 `native/palette.{h,cpp}`

- `struct NativePalette { Color primary, onPrimary, secondary, onSecondary, tertiary, onTertiary, error, onError, surface, onSurface, surfaceVariant, onSurfaceVariant, primaryContainer, surfaceContainerLow, surfaceContainerHigh, surfaceContainerHighest, outline, shadow; bool valid=false, light=false, adapt=true; static NativePalette defaults(); static bool parseHost(std::string_view, NativePalette&); lazer::Look look(bool reduce) const; };`
- `parsePaletteJson(const nlohmann::json& doc, bool light, ...)` 解析 `dark`/`light` 对象（缺失字段回退默认）；`parsePaletteFile(path)`。
- `NativePalette::look(bool reduce)`：按第 1 节公式生成 `Look`；`l.curtains = {light4, light3, dark4, dark3}` 由 `osuPink` 与白/黑线性混合（`mix` RGBA 全通道）；`darker(c, k)` 按 Qt HSV 值缩放（RGB 乘 `1/k` 截断）；`lighter` 乘 `k` 截断；`glowFor(base, surface)` 依 `look.halo.a` 规则：无 surface 时返回 light 混白 .95/dark 混白 .65。
- `PaletteService`：
  - 接口：`void startStandalone(const std::string &path, const std::string &scheme, bool light, bool adapt, const std::string &presetName);`（若 `presetActive` 则先同步解析 preset 文件，失败记录并回退默认完成，不启动提取）；`bool applyHost(std::string_view payload);`；`bool drain();`（消费 eventfd + 应用 worker 快照；返回是否有新调色板）；`const NativePalette &current() const;`、`bool valid() const;`、`void applyStartupCache(const std::string &path);`（托管旧宿主回退：读取 Quick 缓存 `colors.json`，无则忽略）；`~PaletteService()` 停线程/关 fd；`int fd() const`。
  - worker 线程：单线程消费 `pending{path, scheme, generation}`；先查缓存 `colors.json`（`source.path==path && source.scheme==scheme` 且可解析 → 直接解析，不 spawn）；否则 `g_mkdir_with_parents` 私有缓存目录并 `g_spawn_sync` 执行 `nice -n 19 python3 <root>/scripts/theming/template-processor.py <path> --both --scheme-type <scheme> -o <cache>`；成功后按 `generation` 决定是否交付快照（同时带 `path/scheme` 用于去重）；写 `eventfd`；`palette_extract_start scheme=<s> cached=<0|1>`、`palette_applied source=<cache|python|host|preset> light=<0|1> adapt=<0|1>`、`palette_failed reason=<spawn|parse|status>` 均不输出壁纸路径/内容。
  - 主线程 `enqueue(path, scheme, delayMs)`：更新 pending 与代号，经 `TimerManager::instance().start(id, ms, cb)` 去抖（TimerManager 已在主循环 tick/pollTimeout 中）；立即取消旧 timer。`drain()` 只读原子/互斥保护的已就绪快照并更新 `current_`，不阻塞。
  - Bundle：`resources.h` `requireBundle()` 增加 `scripts/theming/template-processor.py` 与 `scripts/theming/lib/__init__.py` 存在检查（dev build 的 `build/scripts` 已链接仓库 `scripts`；release 在 `release.py` `RESOURCES` 增加 `"scripts/theming"`，并把 `"Assets/ColorScheme"` 一并打入、`build.sh` 链接 `Assets` 供开发构建）。脚本缺失/无 `python3` 时 `palette_failed` 并保留回退。
  - 独立模式 preset 解析路径：`resources::root()/Assets/ColorScheme` 与 `$HOME/.config/afloat/colorschemes` 下 `*/<name>.json`（首匹配）；仅 worker/启动线程读取。

### 2.2 `main.cpp` 接线

- `serve()` 创建 `PaletteService palettes;`（shell 时）：
  - 独立 `--shell`：`palettes.startStandalone(wallpaperConfig.path, settings.themeScheme, wallpaperConfig.light, settings.themeAdaptation || !settings.presetScheme.empty(), settings.presetScheme)`（`BarSettings` 新增 `themeScheme="tonal-spot"`、`presetScheme`、`themeAdaptation=true`，在 `project()` 从 `appearance` 读取，`themeScheme` 非法归一 `tonal-spot`）。
  - 托管 `--managed-shell`：`palettes.applyStartupCache(wallpaperConfig.path)` 作为只读旧宿主回退；等待 `palette:` 行。
  - 主循环把 `palettes.fd()` 加入 `fds`；`palettes.drain()` 为真时调用 `applyPalette()`：
    - 更新 `wallpaperConfig.floorDark/floorLight`（`current.light ? floorLight = surface : floorDark = surface`，若 `light` 字段不可靠则两半都从独立提取快照更新；独立模式两半都用 `dark.surface`/`light.surface`）并 `for w: w->setConfig(wallpaperConfig)`（仅目标变化才动画 100ms）；
    - 独立模式：若 `current.light/adapt` 与之前不同或调色板变化 → `look = current.look(reduceMotion)`（或由 `AFLOAT_REDUCED_MOTION`），`barHost->controls.hostLook = look`（含 `look.light` 与 `reduce`），`barHost->controls.refresh()`，`bars[].invalidate()`，更新全局 `palette` 并 `setPalette`；
    - 托管模式：仅更新全局 `palette`（`applyPalette` 读取 `current` 映射到 `Palette` 字段）；`controls.hostLook` 继续由 `look:` 提供；`palette` 有效时同时写入 `controls.themeSurface = p.surface`、`themeAdapt = p.adapt`、`themeRevision++` 供 `BarScene` 使用（独立模式同样写入，且额外用 `current.look(reduceMotion)` 覆盖 `controls.hostLook` / `look` 供新建 `Panel`，`!flashGlow` 时清空 `halo/tickHalo`）。
  - 新命令 `palette:`（`bridge.h` 白名单 64 KiB）：`NativePalette::parseHost` 失败返回 false（reject 该修订）；成功调用 `palettes.applyHost` → `applyPalette()`；trace `palette_host light=%d adapt=%d`。
  - `mounted` 输出块（`barHost`）追加 `puts("palette:1")`。
  - 独立模式每分钟明暗切换：`wallpaperConfig.light` 变化 → `setConfig` 已按两半地板色动画；同时用 `palettes.selectLight(light)`（独立快照含双模式）更新 `look`/`hostLook`/`palette`。
- `BarScene`（`native/bar.cpp`）：`sample()` 中当 `config` / controls 主题变化时更新 `text/sub`；`layout()` 背景色：`const Color surface = host.controls.themeSurface.value_or(light ? barLight : barDark)` 当 `themeAdapt` 为真，否则固定色。`text/sub`：`themeAdapt && hostLook` 时 `text = hostLook->ink`、`sub = hostLook->muted`；否则既有明暗固定。`prepare()` 频谱仍用 `look` accent/tick。`sample()` 需监听 `controls.themeRevision` 变化触发 `dirty`。
- `Controls`（`native/controls.cpp`）：`Flyout` 成员 `Color paper, inkColor, secondary, accent, selectedFill;`（`accent/selectedFill` 成员遮蔽 `lazer::accent/selectedFill` 常量）并在 `rebuild()` 设 `paper = look.face; inkColor = look.ink; secondary = look.muted; accent = look.accent; selectedFill = look.selectedFill;`（无 `hostLook` 回退路径保留既有明暗色）；`music()`/各 panel 中的 `accent`/`selectedFill`/`ink` 引用统一改为成员；`Look` 缺省时回退 `Look{}` 与既有明暗规则。音乐覆盖层同样使用 `look` 令牌。
- `BarSettings`（`bar_state.{h,cpp}`）：`themeScheme`、`presetScheme`、`themeAdaptation` 字段投影；不改写设置。
- `Controls`（`native/controls.h`）：`std::optional<Color> themeSurface; bool themeAdapt = false; uint32_t themeRevision = 0;`。
- 明暗切换：独立模式每分钟 tick 变化时调用 `palettes->selectLight(light)`，切换成功则 `applyPalette()` 并 trace `palette_light light=%d`。

### 2.3 桥接（`services/NativeBridge.qml` / `native/bridge.h` / `native/main.cpp`）

- 4 处同步：`bridge.h` 白名单加入 `palette:`（64 KiB）；`main.cpp` `mounted` 后输出 `palette:1` 并分发 `palette:`；`NativeBridge.qml` 新增 `paletteRequested`（`reconcile()` 重置）与行处理、`nativePalette` 快照（只在 `active && desktop && paletteRequested` 非空，120ms Timer 去抖后 `Qt.callLater(publishNativePalette)`）+ 正则校验纯 ASCII/长度后 `send`；旧宿主/旧二进制互不订阅。
- 快照字段顺序与 `NativePalette::parseHost` 严格一致：`light char, adapt char` + 18 个 `rrggbbaa` hex。

## 3. 验收与门禁

1. 隔离 Niri/Xvfb（1280×800，1× 与 1.25×）私有会话实拍并亲自看图：
   - C1 独立 `--shell`：私有空缓存启动 → 地板先绘回退色首帧；`palette_applied source=python` 后地板过渡到壁纸 `mSurface`、顶栏背景/文字、媒体弹层/媒体覆盖层/launcher 卡面采用壁纸色（取两张色相明显不同的壁纸各一轮，对比颜色确实随壁纸变化；无壁纸/损坏路径/脚本缺失时 `palette_failed` 并回退原固定色，不崩溃）；缓存命中第二轮 `cached=1` 且不再 spawn。
   - C2 独立明暗/减弱：`colorScheme=dark/light/auto`（固定时间）地板与 Look 切到对应调色板半边、100ms 地板过渡；`AFLOAT_REDUCED_MOTION=1` 立即切换；`themeAdaptation=false` 时顶栏/弹层回到固定 Lazer 配色但地板仍取 `mSurface`；`presetScheme=Nord` 时使用预设方案文件颜色。
   - C3 托管真实 Quick 宿主：`mounted` 后日志 `[native] palette subscribed`；新宿主 `palette:` 行到达后地板/顶栏/弹层随宿主壁纸配色（`themeAdaptation=false` 与 `light` scheme 两轮对照 Quick 自身画面）；宿主切换设置/配色后调色板与地板同步更新且无 `reject`；`check-shell.sh --all` 退出码 0。
   - C4 旧版 `1a72bba6` 兼容：旧二进制不打印 `palette:1` → 新宿主不发送 `palette:`、零 `reject`，Quick 壳正常；旧宿主（当前 QML 之前版本）下新二进制不发送订阅且 `palette:` 不出现，启动缓存回退不阻止旧行为。
   - C5 构建/仓库：`meson compile -C ../neon-build/build -j 2` 成功；`bash scripts/check-theme-tokens.sh` 与 `python3 scripts/native-inventory.py | cmp - .specs/native-migration-inventory.md` 通过（如改动 QML IPC/组件声明需更新 inventory）；全程隔离 HOME/私有缓存/总线，不触碰日用入口、`lock-test.qml`、真实 `~/.config/afloat` 或宿主机硬件；不新增自动化测试。
2. 证据落盘 `docs/native-launcher/wallpaper/color.{md,txt,png}`（或 shell 目录）并更新 `docs/native-launcher/wallpaper/README.md` 与 shell README 索引。

## 4. 边界与后续

- **未做**：外部应用主题同步（Muse/终端/opencode 模板、Niri 配色/热键）、`theme-previews.json` 设置面板预览、用户自定义配色方案的保存/编辑、`colors.json` 的双向热监听（托管以 `palette:` 为准，独立仅启动读取设置；运行时改壁纸/方案仍留待设置域单写入者迁移）、锁屏主题、`WallpaperService.revealOrigin` 点击原点、多输出调色板差异。
- 托管模式下 `look:` 继续作为 20 个 UI 角色的权威来源（避免重复推导漂移）；`palette:` 只补充 `mSurface` 地板与全局调色板角色。独立模式的 18 令牌派生按 `LazerTheme` 公式实现，但与 Quick 的逐像素一致性以隔离截图对照为准（`Qt.darker/lighter` 按 HSV 值近似、ColorAnimation 300ms 过渡在 native 中即时应用、无中间帧）。
- Python 取色脚本与 Quick 共用同一 `template-processor.py`（纯标准库，无 Qt 依赖），是 native release 的唯一 Python 运行时依赖；缺失时回退内置调色板并记录日志。
