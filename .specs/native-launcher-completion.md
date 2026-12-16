# M2 启动器与 M1 通用件收口（AC-03 / AC-04 / AC-05）

按 `.specs/neon-deepseek-handoff.md` 工作包 B，对照 `.specs/native-migration.md` AC-04 与 AC-05，把托管启动器常用三模式（应用 / 剪贴板 / 快捷键）收口到不再出现 `classic` 回跳；保留 `Ctrl+4` 作为迁移期对照。不修改日用启动入口、`~/.config/afloat/*`、真实剪贴板或会话电源动作，不新增自动化测试套件。

## 范围与边界

- **三模式收口**：Quick `LauncherPage.qml` 的 `sectionEntries` 只有应用、剪贴板、快捷键三项；原生托管侧栏此前在托管模式额外提供第 4 项「完整启动器」并直接 `hostRequest = "classic"`。移除该额外项与 `id == -8` 分支，使三模式与 Quick 一致；`Ctrl+4` 的 `classic` 迁移期对照保留（仅键盘可达，不占用三模式布局）。
- **保留的回退路径**：Quick `LauncherService.classic()` 与 `scripts/afloat-ipc launcher classic` 不变；`Ctrl+4` 仍把控制权交回 Quick 宿主，用于迁移期对照。
- **复用既有实现**：剪贴板异步数据层（`native/sources.cpp`）、预览视图（`native/clip_preview.h`）、快捷键解析（`native/shortcut_parser.h`）、内置命令确认（`native/confirmation.h` + `NativeBridge.qml` 的 `question/armed/confirmed/refused/completed/withdraw` 握手）均已在本分支历史中，不另造第二套服务或控件。
- **隔离验证**：全程使用私有 `HOME`、私有 D-Bus、私有 Niri/Xvfb、私有 `cliphist` 库与合成条目；不读取宿主剪贴板，不把真实内容写入仓库或日志；确认流程只核对 `question`/`armed`/`withdraw` 意图，不执行真实注销/重启/关机；输入法使用私有 fcitx5 配置；`AFLOAT_REDUCED_MOTION=1`、明暗配色、`1.25×` 缩放分轮实拍。

## 验收条件

- [x] LC1 **三模式收口**：托管侧栏与独立启动器均只显示应用/剪贴板/快捷键三项，不再渲染「完整启动器」入口；`Ctrl+4` 对照仍能切回 Quick `classic` 启动器，退出后原生顶栏与面板正常回归。
- [x] LC2 **剪贴板模式**：私有 `cliphist` 合成条目下实拍双栏文本/长文全文滚动与图片预览；`Shift+Delete` 单条删除、复制的 `wl-paste` 回读、坏条目与 `F5` 重试错误/恢复均符合既有契约，列表代次与预览代次互不污染。
- [x] LC3 **内置命令确认与取消**：托管目录搜索命令 → 打开原生确认页 → 等待宿主 `armed:` → `Esc` 取消；确认页退出后搜索词、分类与选中项恢复，焦点回到启动器；日志仅出现 `cover_open`/`cover_armed`/`withdraw`，未发出真实会话动作。
- [x] LC4 **快速开关与输入稳健性**：连续多次 `toggle`、首帧输入、连续过滤与 `>clip`/`>key` 模式反转无丢字、误激活或残留焦点；面板关闭后 `focus` 归还宿主顶栏。
- [x] LC5 **输入法、减弱动效、明暗与缩放**：私有 fcitx5 拼音预编辑取消/提交不残留；`AFLOAT_REDUCED_MOTION=1` 无位移动效；明暗配色与 `AFLOAT_LAB_SCALE=1.25` 实拍布局/文字/阴影正常。
- [x] LC6 **门禁与回归**：隔离会话内 `scripts/check-shell.sh --all` 退出码 0；`scripts/check-theme-tokens.sh` 与 `scripts/native-inventory.py` 校验通过；旧版 `1a72bba6` 二进制运行同路径零报错且不订阅新能力；未触碰日用入口。

## 证据

实拍、回读与边界记录见 [`docs/native-launcher/parity/m2-closeout.md`](../docs/native-launcher/parity/m2-closeout.md)。
