# M2 启动器与 M1 通用件收口实拍

基线 `d9659994`（含包 A `3341c706`），分支 `feat/native-release`。本包只改 `native/panel.cpp`：托管侧栏从四项收为三项（移除「完整启动器」及 `id == -8` 的 `classic` 回跳），并在快捷键失败态按 Esc 清查询时同步清除失败提示。保留 `Ctrl+4` 作为迁移期对照；未修改 `LauncherService`、`shell.qml`、日用入口、真实配置、真实剪贴板或会话动作。

## 隔离环境

- 1280×800、1× 隔离 Niri/Xvfb，私有 HOME、D-Bus、cliphist 库、fcitx5 配置与合成应用；默认深色测试配置。
- 明暗测试另在私有缓存写双模式 `colors.json` 并把临时 `settings.json` 设为 `colorScheme=light`、`themeAdaptation=true`（不读取宿主配色或壁纸）。
- 快捷键测试在私有 `~/.config/niri/config.kdl`、`binds.kdl` 放临时绑定；系统管理项由隔离 Shell 在私有 HOME 生成，未写真实 Niri 配置。
- 每轮 `check-shell.sh --all` 都在隔离 Shell 存活时执行；所有实拍逐张打开核验。

## 三模式与明暗

侧栏只保留「应用 / 剪贴板 / 快捷键」；亮色方案下外壳、标题栏与卡片均随原生 `look:` 切换为浅色，`light=1` 且布局无异常。

![亮色方案下的三模式侧栏](m2-light-open.png)

- 日志：`event=look light=1 reduce=0 glow=1`；`mode source=2`、`results count=9`。
- `Ctrl+4` 仍触发 `hostRequest="classic"`，实测切回 Quick 启动器外观后再按 Esc 原生顶栏正常回归（`m2-classic.png`）。新版本不再从侧栏提供「完整启动器」，仅保留该键盘对照。
- 边界：亮色实拍使用的是私有缓存中的合成双模式 Material 调色板，未验证真实壁纸提取链路；`themeAdaptation=false` 时即使 `colorScheme=light` 仍按既有规则回退固定深色调色板。

![Ctrl+4 切回 Quick classic](m2-classic.png)

## 剪贴板

私有 `cliphist` 中写入 5 条合成记录（新→旧：Omega、二进制坏条目、320×180 PNG、40 行长文、Alpha）。

| 图片预览与坏二进制行 | 长文滚动到底，底栏保持总字符数 |
|---|---|
| ![图片预览](m2-clip-image.png) | ![长文滚动](m2-clip-long.png) |

- 图片按预览区宽度等比缩放；左列坏条目显示「二进制数据 / application/octet-stream」，右栏不崩。
- 40 行长文滚到 Line 040，右栏底栏仍显示 `text/plain · 2479 字符`。
- 回车复制 PNG 后私有 `wl-paste` 回读 1979 字节，SHA-256 与种子 PNG 一致（`SAME_PNG True`）。
- `Shift+Delete` 删除当前选中图片行后 `cliphist list` 从 5 条变 4 条，仅图片 ID 4 消失。
- 失败与 F5 重试：私有 PATH 中的 `cliphist` wrapper 让 ID 1 首次 `decode` 失败，右栏显示 `无法读取剪贴板预览 · F5 重试`；按 F5 再解码成功后原位恢复正文与 `text/plain · 17 字符`，列表、选中与焦点未重开。

| 预览失败 | F5 重试恢复 |
|---|---|
| ![预览失败](m2-clip-error.png) | ![重试恢复](m2-clip-retry.png) |

## 命令确认与取消

输入 `logout` 搜索结果首项「注销」，回车进入原生全屏确认页：暗幕、居中 `logout` 图标与「注销」，底部 `Enter 确认 / Esc 取消`。250 ms 后宿主下发 `armed:`；按 Esc 仅发出关闭，未发出 `confirmed:`/`completed:`，无真实会话动作。

![原生确认页](m2-confirm.png)

取消后启动器恢复查询 `logout`、分类「系统」与选中项，编辑器焦点可继续输入（截图显示同一查询与选中行）。

![取消后恢复查询与选中项](m2-confirm-restored.png)

日志摘录：`event=cover_open` → `event=cover_armed` → `event=cover_close`；未出现确认完成或动作执行。

## 快捷键模式

私有 Niri 配置 + Shell 私有管理项共 9 条：全部分类计数 `Apps 1 / Other 1 / Shell 5 / Windows 2`，行内组合键与说明分列、无遮挡。

| `>key ` 全量结果 | 失败态与提示 |
|---|---|
| ![快捷键全量](m2-shortcuts.png) | ![快捷键动作失败](m2-shortcut-failed.png) |

- `>key focus` 过滤到 2 行（`Mod+Y focus-column-left`、`Mod+N focus-column-right`）。
- `Ctrl+Enter` 只复制组合键：私有 `wl-paste` 读回 `Mod+Y`，面板退出；未执行动作。
- `Enter` 执行选中绑定 `focus-column-left`：隔离 Niri 存活，面板关闭。
- 故意配置无效动作 `Mod+B { invalid-retry-action; }` → Enter 后面板保持打开，标题栏显示 `操作失败 · Ctrl+Enter 复制组合键`；按 Esc 清空查询回到 `>key ` 全量并同步清除失败提示（此前实现会残留失败标题，本包已修）。
- `Ctrl+1/2/3` 均可切换三模式；从剪贴板模式用 `Ctrl+A` 输入 `>key focus` 可直接切换并过滤，不残留旧模式行。

## 快速开关、首帧输入与模式反转

- 首帧输入：`toggle` 后立即键入 `quartz`，日志 `event=opening` 到首字节 `event=input bytes=1` 约 64 ms；输入 6 字节后 `results count=4` 并正确显示 Quartz Lab / Tool 1–3。
- 连续过滤：快速输入、连续退格再追加后查询为 `quartz tool 3`，仅剩 1 条匹配，末字符与光标正常。
- 模式反转：`>clip ` → `>key focus` → `>clip ` → `>key focus` 反复切换，行集与预览各自正确，无旧模式残留；`Esc` 依次清查询、关闭面板。
- 连续 `toggle`：6 次快速 toggle 后为关闭；再 3 次后为打开并可立即输入过滤；最终关闭。日志 `event=opening` 7 次、`event=closing` 7 次、`event=focus entered=0 editable=0` 7 次一一配对，无残留键盘焦点。

![首帧输入](m2-stress-first.png) ![模式反转到快捷键](m2-stress-reverse.png)

![连续开关后关闭](m2-stress-closed.png)

## 输入法、减弱动效与 1.25× 缩放

- 私有 fcitx5 拼音：`nihao` 出现预编辑；Esc 取消（`preedit active=1 → 0`）；再次输入空格提交（`input bytes=6`，「你好」）；随后输入 `zaijian` 在预编辑中途关闭面板，重开后搜索框为空、无残留预编辑或候选。
- 减弱动效：`AFLOAT_REDUCED_MOTION=1` 时 `event=look reduce=1`，打开后 80 ms 首帧面板与列表已完整就位，无波幕位移中间态（`m2-reduced-early.png`）。
- 1.25× 缩放：Niri 输出 `logical=1024x640 mode=1280x800`、`detected_fractional_scale=1.250`；面板 `event=configure width=1024 height=592 scale=1.250`。实拍文字、图标、圆角与侧栏三模式清晰无裁切，`check-shell.sh --all` 退出码 0。

| 拼音候选 | 提交「你好」 | 1.25× 搜索 |
|---|---|---|
| ![拼音预编辑](m2-ime.png) | ![提交结果](m2-ime-committed.png) | ![1.25× 缩放](m2-scale.png) |

## 门禁与旧版回归

- 所有隔离会话（`run4`–`run11`）`scripts/check-shell.sh --all` 退出码均为 `0`（`no QML errors, no service failures`）。
- `bash scripts/check-theme-tokens.sh`：`every LazerTheme reference names a declared member`（退出码 0）。
- `python3 scripts/native-inventory.py | cmp - .specs/native-migration-inventory.md`：退出码 0。
- 旧版兼容：`AFLOAT_NATIVE=../artifacts/launcher-1a72bba6/afloat-native` 走同路径启动、打开、输入 `quartz`、Esc 关闭，`check-shell.sh --all` 退出码 0；旧二进制字符串不含 `bar-media:1` / `bar-notices:1` / `bar-calendar:1` / `bar-fullscreen:1` 任一能力令牌，确认不会订阅新能力。旧版自身仍显示四项侧栏（含「完整启动器」），属于旧构建外观，新宿主对其保持兼容。
- 二进制 SHA-256：旧版 `6cf31aa43f2cbb8ce8f968dcc5dcf2e89480b9b14743286ed57fd714e5d362c4`；本包新构建 `7f8b1c2d9d69950e5e88b782f7ade97a02f2e037fee9b12efef7c8c1f2cb62dd`。

![旧版二进制仍可打开并搜索](m2-old-open.png)

[隔离日志压缩包](m2-evidence.tar.gz) · [验收规格](../../../.specs/native-launcher-completion.md)

## 边界

- 未执行真实注销/重启/关机/锁屏，确认流只验证到原生确认页的开、armed、取消与恢复；`Ctrl+4` 回退 Quick 仍依赖具名 Quick 宿主。
- 剪贴板图片/长文/二进制均为私有合成条目；未读取宿主剪贴板，也未逐一覆盖所有解码格式。
- 亮色只验证了合成调色板下原生 `look:` 全链路，不含壁纸取色与外部应用主题同步（属交接文档第 5 节未奠基区）。
