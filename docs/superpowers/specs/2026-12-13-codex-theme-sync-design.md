# Muse 配色同步设计

- **日期**：2026-12-13
- **状态**：已批准（双文件 + 自动切 config 方案）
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
