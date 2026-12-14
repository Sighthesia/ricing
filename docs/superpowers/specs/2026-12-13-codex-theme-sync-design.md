# Muse 配色同步设计

- **日期**：2026-12-13
- **状态**：已批准；2026-12-14 修订为 ANSI 索引动态版（见文末），取代下文双文件自动切方案
- **目标分支**：`lazer`

## 原始需求

> 能否增加 codex-cli 配色 —— 按能同步亮暗色的来。

即：Afloat 的亮/暗切换时，Muse 的语法主题自动跟随，不需要每次手动
在 Codex 的 `/theme` 选择器里重选。

## Codex 侧事实（本机 codex 二进制 + 上游源码核对）

- 自定义主题是 `$CODEX_HOME/themes/<名>.tmTheme`（plist），主题名取文件主名；
  `~/.codex/config.toml` 的 `[tui] theme = "<名>"` 选中它。Codex 自带主题同理
  是成对文件（深色 ada / 浅色 davinci 等），没有单文件双变体机制。
- 主题在启动时加载，没有文件监听热重载：运行中的 Codex 不会因为
  `.tmTheme` 或 config.toml 被外部改写而换色，在 Codex 里用 `/theme`
  重选一次（选择器会重新读文件）或重启 Codex 才生效。这是 Codex 的
  既定行为，与 opencode 的双变体单文件（文件内含亮暗两半、opencode 自己
  按模式取半边）不同，不能照搬。
- 自带主题（ada/davinci 等）的 scope 结构很小：全局前景 + `codex.accent`
  + comment/string/keyword/support/constant/punctuation + diff 的
  inserted/deleted，**不设背景色**——正文直接落在终端背景上，透明终端的
  壁纸透光得以保留。语义徽章另有 `codex.secondary/info/success/warning/
  danger` scope，缺失时回落到状态色。

## 方案（已批准）

照 herdr 的双模式同步模式（两份模式专用模板 + apply 按模式写宿主配置）：

1. 新增两份模板 `codex-theme-dark.tmTheme` / `codex-theme-light.tmTheme`，
   分别引用调色板的 `.dark` / `.light` token（与 herdr-dark/light 同一
   机制，每次 apply 两份都会渲染）。产物写到
   `~/.codex/themes/afloat-dark.tmTheme` / `afloat-light.tmTheme`。
2. `apply_app_themes.py` 新增 `sync_codex_theme(home, mode)`：把
   `~/.codex/config.toml` 里 `[tui]` 段的 `theme` 改为
   `afloat-dark` 或 `afloat-light`。只动这一处——`[tui]` 段内替换 `theme`
   行、没有就插入到段头、没有 `[tui]` 段就追加；其它键（含
   `[tui.model_availability_nux]` 等子段）和注释原样保留。config.toml
   不存在时跳过（不凭空造 Codex 配置），与 herdr 同一守卫。异常不外抛，
   记警告后继续其余同步。
3. scope 映射沿用 opencode 模板已验证的语义对应（primary/secondary/
   tertiary/error 与 Afloat 既有 TUI 模板的惯例一致），diff 行用
   `tertiary_container` / `error_container` 配 `on_*_container` 前景。
   浅色模式的强调色按 opencode 模板同款 `set_lightness` 压暗保对比，
   深色模式的 error 提亮。全局只设前景、不设背景。

被否决的做法：

- **单文件原地重写**（pi 模式）：`afloat.tmTheme` 按模式覆写、config 只
  设一次。Codex 不监听文件，运行中一样不生效，省不了重启；且主题名不
  区分亮暗，在 `/theme` 列表里看不出当前是哪一半。
- **双文件只生成**（opencode 模式）：config 不动、手动 `/theme` 选。
  零侵入，但亮暗不会自动跟随，不满足「同步亮暗色」的需求。

## 已知边界

- 开着 `appearance.syncAppThemes` 时，每次 apply 都会把
  `[tui] theme` 改回 `afloat-{mode}`：在 Codex 里手动 `/theme` 换到别的
  主题，下一次配色 apply（模式翻转、壁纸色变化、重启 shell）会被覆盖回
  Afloat。这是「同步」的定义本身，与 herdr 的托管块同理；关掉同步开关
  即恢复手动选择。
- 路径写死 `~/.codex`（与 herdr 写死 `~/.config/herdr` 同一先例）；
  设了非默认 `CODEX_HOME` 的用户暂不支持。
- 键的 TOML 写法只认 `[tui]` 段内的 `theme = "..."` 整行；行尾注释会被
  新行丢掉。其它一切原样。

## 验证

沙盒跑 `apply_app_themes.py --home-prefix <tmp>` 两次（dark / light，
用内置预设调色板）：产物能被 plist 解析、所有颜色是 `#RRGGBB`、
config.toml 的 `[tui] theme` 正确切换且其余内容不变、重复跑幂等、
config 不存在时不报错。不动真实 `~/.codex`。

---

## 修订（2026-12-14）：ANSI 索引动态版取代双 RGB 文件

### 实测根因

双 RGB 版落地后实测：系统（Afloat）变为暗色时，运行中的 Codex 不换配色。
核对本机 Codex 0.177.4 与上游源码后确认这是上游限制，不是同步没触发
（文件与 config 都已正确写入）：

- 主题解析只有两条路径——启动时 `set_theme_override`（OnceLock，只调
  一次）与 `/theme` 选择器选中时的 `SyntaxThemeSelected`。外部改
  config.toml / `.tmTheme` 文件没有任何重读路径；`restore_runtime_theme_
  from_config` 也只用内存里的旧 `local_settings`，且只在切工作目录等
  时机被调。
- Codex 的 PaletteSource 订阅终端 DECSET 2031 变色通知并重查 OSC 10/11，
  但只更新终端默认色缓存后重绘一帧，不重解析语法主题。连它自己的
  自适应默认主题（按终端背景亮度选深/浅）也是启动时定死。

### 修订方案

改为单份 **ANSI 索引色** 主题 `afloat.tmTheme`（`tui.theme = "afloat"`
只设一次）：Codex 对索引色（plist `#RRGGBBAA`、AA=00、RR=槽位号，即
bat ansi/base16 的编码）的处理是直通终端调色板，槽位 0–15 不做 RGB
量化、也不被模式判定回退。终端在当前调色板下实时渲染已画格子，故
kitty 随 Afloat 亮暗翻转重载调色板时，运行中的 Codex 界面随之变色，
无需重启。第一次加载该主题仍需重启 Codex 或在 `/theme` 里重选一次。

槽位借用 kitty 模板的语义映射（亮暗值翻转、槽位归属不变）：1=error、
2=primary、3=secondary、4=tertiary、8=outline（弱化文字）、15=
on_surface（主文字）。scope 归属与 RGB 版一一对应。

### 接受的损失（索引版固有，用户已知情选择）

- 弱化文字没有 on_surface_variant 槽位，只能用 outline：深色下约
  2.1:1（Dracula/Catppuccin 实测），比 RGB 版暗一档；
- 浅色强调槽位是原始浅色 token（secondary/tertiary/error 约
  2.6–4.8:1），不及 RGB 版 `set_lightness` 压暗后的可读性；
- diff 行只有前景色、没有行底色（槽位里没有合适的容器底色）。

这些都可后续单独修（例如 kitty 浅色槽位统一压暗），不在本次范围。

### 未验证边界

- herdr pane 内索引色是否原样透传到外层 kitty 未实测。若 herdr 按 pane
  快照把索引色转成 RGB，herdr 里的 Codex 仍不会动态变，需在 herdr 内
  重启 Codex 或重选主题；直连 kitty 的 Codex 不受此限。

### 验证

沙盒 dark/light 两路：产物为同一份静态索引文件（plist 可解析、颜色
全部形如 `#XX000000` 且槽位 ≤15）、config 的 `[tui] theme` 只写一次为
`afloat` 且其余不变、旧 `afloat-dark/light.tmTheme` 被清理、重复跑
幂等、config 不存在时不报错。不动真实 `~/.codex`。
