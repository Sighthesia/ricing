# 区域 2 · 配置单写者租约与启动器 rail 状态写回（AC-14 首个写入交接域）

> **状态**：已实现并验收，证据见 [`docs/native-launcher/shell/config-lease.md`](../docs/native-launcher/shell/config-lease.md)（C1–C4 通过：独立 6/6、1.25× 6/6、托管真实 Quick 宿主 8/8 且 gate 退出码 0、旧版 `1a72bba6` 兼容 4/4 且 gate 退出码 0；`reject` 均为 0）。在 [native-config-store.md](native-config-store.md) 的合并写入器之上，先把 `launcher.json` 的 `railExpanded` 交给 Native 单写者：独立模式直接写回，托管模式通过 `config-lease:1` 双向握手取得租约后写回，Quick `LauncherService` 在租约期间暂停自己的 `launcher.json` 写入但仍持有实时 UI 状态（由 Native 的 `rail:0|1` 同步）。`settings.json` / `layout.json` 仍由 Quick 唯一写，`LauncherService` 之外的文件监听不变；不改 `scripts/afloat-ipc`、`scripts/afloat-session`、日用入口或真实配置桶。

## 1. 写回与租约契约

| 项目 | 规则 |
| --- | --- |
| 写回域 | 仅 `launcher.json` 的 `railExpanded` 布尔字段；经 `ConfigStore::update("launcher", ...)` 合并写入，保留未知顶层/嵌套 key、key 顺序、数组与重复项，写前版本备份（`backups/launcher.json.vNNNN.bak`），原子替换，保留权限 |
| 独立模式 | `--shell` / 独立 `--launcher` 面板点击收起/展开 rail 时直接 `ConfigStore::update` 写 `launcher.json`；启动时 `ConfigSnapshot::readRail()` 回读；写入失败不崩溃，界面仍切换并在 trace 记录 `rail_write ok=0` |
| 租约请求 | 托管子进程（`--managed-launcher` 与 `--managed-shell`）打印 `mounted` 后输出能力行 `config-lease:1`（请求写租赁约）；仅在宿主回复授权后才写盘 |
| 租约授权 | `NativeBridge.qml` 在 `root.mounted && line === "config-lease:1"` 时：设 `configLeaseActive = true`、`Services.LauncherService.railExternalWriter = true`、`console.info("[native] config lease granted", generation)`，并 `send("config-lease:1")` 回执；每代只授权一次 |
| Native 接纳 | `native/main.cpp` stdin 分发收到 `config-lease:1` 后设 `index.configLease = true` 并 trace `config_lease granted=1`；托管面板点击 rail 时：若 `index.configLease` 先经 `ConfigStore` 写盘再向宿主输出 `rail:0|1`；若无租约（旧宿主）只输出 `rail:0|1`，沿用 Quick 写入，不回退/不重复写 |
| Quick 暂停 | `LauncherService.qml` 新增 `railExternalWriter` 属性（默认 `false`）与 `setRailExternalWriter(bool)` 语义；`onRailExpandedChanged` 仅在 `_railAdopted && !railExternalWriter` 时写 `railStateFile`；`railExpanded` 实时值仍随 Native `rail:0|1` 更新 |
| 租约释放 | `NativeBridge.qml` 在 `!wanted` 停止路径、`child.onExited`、`reconcile()` 启动新代前调用 `releaseConfigLease()`：`configLeaseActive = false`、`LauncherService.railExternalWriter = false`、`console.info("[native] config lease released", generation)`；Quick 在之后的 rail 变化恢复写入，不主动覆盖 Native 已写文件 |
| 兼容 | 旧宿主忽略未知行 `config-lease:1`、不回执 → 新 Native 不写盘，Quick 继续旧路径；旧 Native 不请求租约 → 新 Quick 的 `railExternalWriter` 保持 `false`，行为不变；`bridge.h` 把 `config-lease:` 加入 64 KiB 行白名单桶，`reconcile()` 重置 `configLeaseActive = false` |
| trace/日志 | Native：`config_lease granted=1`、`rail_write ok=1 created=0|1 backup=0|1`、`rail_write_failed error=<reason>`；Quick：`[native] config lease granted <gen>` / `released <gen>`；不打印路径或配置值 |
| 失败与边界 | 写盘失败时界面仍切换、仍输出 `rail:0|1`，trace 记录 `rail_write_failed`，文件保持原字节；托管模式若在写盘后、输出 `rail:0|1` 前崩溃，文件与 Quick 内存态可能短暂不一致，重启后以文件为准（已记录边界）；单输出/多输出均只有一份 `launcher.json`；不同时写其它配置文件 |

## 2. 实现要点

- `native/apps.h`：`AppIndex` 增加 `bool configLease = false;`。
- `native/panel.cpp`：引入 `config_store.h`；`id == -3`（rail 收起/展开）改为统一更新 `index.railExpanded`，当 `!index.managed || index.configLease` 时调用 `ConfigStore::update("launcher", ...)` 写 `railExpanded` 并 trace `rail_write` / `rail_write_failed`；随后保持原有 `if (index.managed) puts("rail:0|1")`。
- `native/main.cpp`：`mounted` 输出块在 `puts("mounted")` 后追加 `puts("config-lease:1")`（两种托管模式均发）；stdin 分发新增 `else if (cmd == "config-lease:1") { index.configLease = true; trace("config_lease", "granted=1"); }`。
- `services/NativeBridge.qml`：新增 `property bool configLeaseActive: false`、`releaseConfigLease()`；SplitParser 增加 `config-lease:1` 分支；`reconcile()` 重置 `configLeaseActive = false` 并调用释放；`onExited` 释放。
- `services/LauncherService.qml`：新增 `property bool railExternalWriter: false`；`onRailExpandedChanged` 守卫 `!root.railExternalWriter`。
- `native/bridge.h`：`config-lease:` 纳入 64 KiB 行长度白名单分组。

## 3. 验收与门禁

1. C1 独立写回：私有桶种子 `launcher.json` 含 `{"railExpanded":true,"unknownKey":42,"nested":{"keep":true}}`；`--shell` 会话中打开启动器并点击收起 rail：`launcher.json` 变为 `railExpanded:false` 且未知 key/嵌套保留；`backups/launcher.json.v0001.bak` 与种子字节相同；重启后打开启动器仍为收起窄栏；再展开恢复 `true` 并生成 `v0002` 备份。
2. C2 托管租约（真实 Quick 宿主，隔离私有会话）：种子同样带未知 key；宿主日志出现 `[native] config lease granted <gen>`，native 日志 `config_lease granted=1`；点击 rail 收起：`launcher.json` 由 Native 合并写回（未知 key 保留、备份生成），宿主 `reject` 计数 0，`scripts/check-shell.sh --all` 退出码 0；停止子进程后宿主日志出现 `config lease released`。
3. C3 旧宿主兼容：用旧版 `1a72bba6` 二进制配合当前 Quick 宿主（`--managed-shell`）打开启动器并点击 rail：新宿主不授权租约，旧 Native 也不请求，Quick 仍可正常写回，gate 退出码 0、`reject` 0；确认旧版行为无回归。
4. C4 门禁：`meson compile -C ../neon-build/build -j 2`、`bash scripts/check-theme-tokens.sh`、`python3 scripts/native-inventory.py | cmp - .specs/native-migration-inventory.md`、`git diff --check` 通过；隔离会话不触碰日用入口、真实配置、`lock-test.qml` 或宿主机硬件。
5. C5 证据落盘 `docs/native-launcher/shell/config-lease.{md,txt,png}` 并更新 `docs/native-launcher/shell/README.md` 索引；亲自查看实拍图像。

## 4. 边界与后续

- `settings.json`（偏好、外观等）与 `layout.json` 仍由 Quick 唯一写，Native 设置中心继续发 `adjust:`/`edit:` 意图；本包仅把 `launcher.json` rail 字段的写入权移交 Native，作为单写者 lease 机制的首个落点。
- 不实现设置中心/布局编辑器/外部主题/Niri 生成写回，不改 `scripts/afloat-ipc` 默认后端、`scripts/afloat-session`、日用启动入口。
- 后续包再把同一租约协议扩展到 `settings.json` / `layout.json` 的写入交接与 Quick 文件监听暂停/恢复状态机。
