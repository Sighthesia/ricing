# 区域 2 · 配置合并写入器与版本备份（AC-14 写入权基础）

> **状态**：已实现并验收，证据见 [`docs/native-launcher/shell/config-store.md`](../docs/native-launcher/shell/config-store.md)（C1–C4 通过：保真合并/备份版本/原子失败回退/跨进程锁与并发/保留 10 份；隔离 Niri 写入→重启回读→回滚实拍 46/46；托管与旧版 `check-shell.sh --all` 均退出码 0、零 `reject`）。为 [native-config-writer-ipc-prep.md](native-config-writer-ipc-prep.md) 第 2、5 节定义的合并写回契约落第一版原生实现：`native/config_store.{h,cpp}` 与 `afloat-native --config-set` 离线写入口。**不切换托管写入权、不改 `scripts/afloat-session` / `scripts/afloat-ipc` 默认后端、不启用双向监听回环、不启用 Quick 监听暂停**；托管模式下 `settings.json` / `layout.json` / `launcher.json` 仍由 Quick 唯一写，Native 只读快照 + 发意图。本包只提供独立 `--shell` / 离线工具可显式调用的安全合并写回，并用隔离私有桶验证保真、备份、原子性与界面回读。

## 1. 写入契约

| 项目 | 规则 |
| --- | --- |
| 桶解析 | 复用 `ConfigSnapshot::directory()`（原 `stateDir()`）：优先 `AFLOAT_STATE_DIR`，否则 `g_get_user_config_dir()/quickshell/afloat/shell.qml` 的 MD5 落到 `g_get_user_state_dir()/quickshell/by-shell/<md5>`；绝不按工作树/`realpath`/cwd 生成桶 |
| 支持文件 | 仅 `settings.json` / `layout.json` / `launcher.json`（CLI 名 `settings` / `layout` / `launcher`）；未知文件拒绝 |
| 合并语义 | 读取原字节按 `nlohmann::ordered_json`（保序对象）解析，根必须为对象（缺失视为 `{}` 新建，非法 JSON/非对象拒绝且不改目标）；只改目标路径上的值，保留未知 key、对象 key 顺序、数组顺序、重复条目与重复 `instanceKey`；大整数按整数节点读写不经过浮点；新 key 追加在对应对象末尾 |
| 路径语法 | `key` 以 `.` 分隔，可用 `[n]` 数组下标（`0 ≤ n < size`，不可越界创建）；缺中间对象时仅创建对象节点；遇到非对象/数组或数组越界返回错误；空段、空 key、非法括号、负下标拒绝；key 可含 `:`（如 `widgetInstanceSettings.brightness:0.levelReadout`） |
| 值编码 | CLI 第三个参数按严格 JSON 解析（数字/布尔/`null`/带引号字符串/数组/对象/带引号对象 key），非法 JSON 退出 2 且不改文件 |
| 跨进程锁 | 同桶 `<dir>/.config-write.lock` 上 `flock(LOCK_EX)` 串行化所有写入；进程退出自动释放；`EINTR` 重试 |
| 写前备份 | 目标存在时把**原文件精确字节**写入同桶 `backups/<file>.vNNNN.bak`（4 位起递增版本，0600，`O_CREAT|O_EXCL`，写入后 `fsync` 文件并 `fsync` 备份目录）；备份失败则中止写入、目标不变。成功发布后仅保留最新 10 份本工具备份，更旧匹配 `^<file>\.v[0-9]{4,}\.bak$` 的文件删除；不触碰目录内其它文件 |
| 原子替换 | 目标存在时必须是普通文件（符号链接/目录拒绝），保留原权限位（新文件 0600）；同目录 `mkstemp` 临时文件 `.afloat-config-XXXXXX`（0600），写完 `fsync`，`fchmod` 保留模式，`rename` 覆盖，随后 `fsync` 目录；任何失败清理临时文件，目标保持原字节；已生成的备份保留 |
| 目录创建 | 桶目录缺失时 `g_mkdir_with_parents(dir, 0700)`；`backups/` 缺失时创建 0700；失败按错误返回 |
| 输出 | CLI 成功 stdout：`ok <file>`（首次创建追加 ` created=1`；有备份追加 ` backup=backups/<name>.vNNNN.bak`）；失败 stderr：`config-store: <file>: <reason>`，退出码 `1`（IO/备份/锁/解析/状态错误）或 `2`（用法、未知文件、非法路径、非法 JSON）；不打印配置值/原始路径/用户标识 |
| trace | 离线 CLI 不启动 Wayland 循环、不写常规 trace 日志；不新增桥能力、不改 `bridge.h` 白名单、不改 `NativeBridge.qml` |

## 2. 实现要点

- `native/config_snapshot.h`：暴露 `static std::filesystem::path directory();`；`config_snapshot.cpp` 原匿名 `stateDir()` 实现改为该静态方法，`read()` / `stage()` / `readRail()` 复用。
- `native/config_store.h`（新）：`ConfigStore::Result { ok, created, backup, error }`；`static Result set(std::string_view file, std::string_view path, std::string_view jsonText);`；`static Result update(std::string_view file, const std::function<void(nlohmann::ordered_json &)> &mutate);`（供未来设置/布局/启动器写回调用，回调抛异常则中止不改目标）；`static int cli(const char *file, const char *path, const char *jsonText);`。
- `native/config_store.cpp`（新）：路径解析（`Segment { bool index; size_t value; std::string key; }`）、对象/数组定位与写入、字节读取/写入循环、`mkstemp`/`fsync`/`rename`、备份版本扫描与保留、`flock` 锁 RAII。错误原因限定为短固定字符串（`unknown file`、`invalid path`、`invalid value`、`invalid json`、`not an object`、`path type mismatch`、`index out of range`、`cannot lock`、`backup failed`、`write failed`、`symlink refused` 等）。
- `native/main.cpp`：CLI 入口在 `--stage-config` 之前处理 `argc == 5 && argv[1] == "--config-set"` → `ConfigStore::cli(argv[2], argv[3], argv[4])`；`--config-set` 不需要 Wayland 连接。用法字符串补充该命令。
- `native/meson.build`：源码列表加入 `src/config_store.cpp`。

## 3. 验收与门禁

1. 独立私有桶 CLI 往返演练（隔离 `AFLOAT_STATE_DIR`，不依赖 Wayland；全部断言由临时 lab 脚本完成，不入库、不是自动化测试套件）：
   - C1 保真：夹具覆盖 10 个 `settings` 域 + 未知顶层/嵌套 key、大整数 `1234567890123456789`；`layout.json` 含 `version/layoutModel/widgets`、重复 `instanceKey`（一条 disabled）、未知字段与旧版 `legacySections/left/center/right`；`launcher.json` 含未知 key。逐次 `--config-set` 后核对：已知字段更新、未知 key/顺序保留、数组顺序与重复条目保留、大整数精确、新 key 追加末尾；备份 `v0001.bak` 字节等于原文件且第二次写入递增 `v0002`；``--inspect-config`` 能解析新文件。
   - C2 原子与失败：非法 JSON / 非法路径 / 数组越界 / 未知文件退出 2 且原字节不变；`backups` 被普通文件占据导致备份失败退出 1、目标不变、无临时文件；先把桶目录设为只读（备份目录仍可写）使临时文件创建失败退出 1、目标不变、无临时文件；目标为符号链接被拒绝且链接/指向文件未变；用 `flock` 占住 `.config-write.lock` 时并发 CLI 阻塞至锁释放后成功；并发两个不同字段写入均成功且最终均生效；备份超过 10 份时仅保留最新 10 份。
2. 隔离 Niri/Xvfb 实拍回读：私有桶种子 `settings.json`（暗色 wallB、height 48、faithful）+ 自定义 `layout.json`（左侧 launcher/media、中央 workspaces/clock、右侧 volume/brightness/notifications + 重复 `instanceKey` disabled 项 + 未知字段）+ `launcher.json`；启动 `afloat-native --shell` 截 `01-before.png`；退出后经 `--config-set` 改 `bar.height=64`、`appearance.colorScheme="light"`、`layoutModel.widgets[3].enabled=false`（关闭 clock）、`railExpanded=false`，`--inspect-config` 核对 `height=64`/`railExpanded=false`，重启截 `02-after.png` 并打开 launcher 截 `03-after-launcher.png`（rail 收起）；再经 `--config-set` 回滚为 height 48 / dark / clock true / railExpanded true，重启截 `04-rollback.png` 并核对 `--inspect-config`。亲自查看图像确认高度、明暗、时钟增删与 launcher rail 一致，且未知字段/重复项仍在。
3. 门禁：`meson compile -C ../neon-build/build -j 2` 退出码 0；`bash scripts/check-theme-tokens.sh`、`python3 scripts/native-inventory.py | cmp - .specs/native-migration-inventory.md` 通过；新二进制托管真实 Quick 宿主会话内 `scripts/check-shell.sh --all` 退出码 0、零 `reject`；旧版 `1a72bba6` 二进制同宿主兼容回归退出码 0；全程隔离 `HOME`/XDG/私有会话，不触碰日用入口、真实配置、`lock-test.qml` 或宿主机硬件；不新增自动化测试套件。
4. 证据落盘 `docs/native-launcher/shell/config-store.{md,txt,png}` 并更新 `docs/native-launcher/shell/README.md` 索引。

## 4. 边界与后续

- 本包不把 `--config-set` 暴露给 `NativeBridge`/IPC，不在托管模式写任何配置文件；Quick 仍是托管模式唯一写入者。设置中心与布局编辑的写回接线、单写入者 lease 与 Quick 监听暂停/恢复仍留后续包。
- 不实现外部主题/Niri 配置生成与受管片段替换、壁纸缓存写回、应用主题模板写回或回退演练（AC-16）。
- 不切换 `scripts/afloat-ipc` 默认后端、不改 `scripts/afloat-session`、`afloat-native` 日用入口、`binds.kdl`、`misc.kdl`、`Afloat/Native/mode`。
- 写回后的热重载仍按现有只读快照：独立 `--shell` 重启/新进程读取新文件；托管模式 Quick 监听到外部改动时会重载（本包不修改该路径）。
