# 配置合并写入器与版本备份验证记录

对应规格：[`.specs/native-config-store.md`](../../../.specs/native-config-store.md)（AC-14 写入权基础）。

## 验证环境与命令

- 隔离 Niri/Xvfb（1280×800，1×）、私有 D-Bus、完全隔离的 `HOME`/XDG；配置写入只落在 `AFLOAT_STATE_DIR` 指向的私有桶，不触碰真实 `~/.config/afloat/*`、真实 `-c afloat` 桶、日用启动入口或 `lock-test.qml`。
- 临时实验室脚本 `../lab-config/lab.py`、`sheet.py`（未入库）：`lab.py` 在隔离会话中直接调用 `afloat-native --config-set` / `--inspect-config` 完成保真与故障演练（fixture 覆盖 10 域 shapes、未知顶层/嵌套 key、大整数、重复 `instanceKey`、旧版 layout 字段、符号链接/只读目录/flock 占锁/并发/保留策略），再启动独立 `afloat-native --shell` 读取私有桶并 `grim` 截图（`AFLOAT_REDUCED_MOTION=1` 跳过揭示动画）；`sheet.py` 拼图。
- 本包未接入 `NativeBridge`/IPC/设置中心；托管模式 Quick 仍是唯一写入者，新二进制只新增离线 `--config-set` 入口并复用 `ConfigSnapshot::directory()` 桶解析。
- 全程未新增或运行任何自动化测试套件。

```bash
cd source && source ../env.sh && meson compile -C ../neon-build/build -j 2

# 隔离会话内运行保真演练 + 写入→重启回读→回滚实拍
env PATH=/usr/bin:/bin:/usr/local/bin:$PATH \
  PYTHONPATH=/home/Sighthesia/.local/lib/python3.14/site-packages \
  AFLOAT_NATIVE=$(realpath ../neon-build/build/afloat-native) \
  scripts/isolated-session.sh scripts/isolated-niri-run.sh --command \
  /usr/bin/python3 ../lab-config/lab.py ../lab-config/runs/<fresh-outdir>

# 单次离线写入示例（AFLOAT_STATE_DIR 指向私有桶；无 Wayland 也可执行）
AFLOAT_STATE_DIR=<bucket> afloat-native --config-set settings bar.height 64
AFLOAT_STATE_DIR=<bucket> afloat-native --config-set layout layoutModel.widgets[3].enabled false
AFLOAT_STATE_DIR=<bucket> afloat-native --config-set launcher railExpanded false

# 托管门禁与旧版兼容（复用 lab-ipc/host.py，验证本包未影响托管宿主）
env PATH=/usr/bin:/bin:/usr/local/bin:$PATH \
  PYTHONPATH=/home/Sighthesia/.local/lib/python3.14/site-packages \
  AFLOAT_NATIVE=$(realpath ../neon-build/build/afloat-native) \
  scripts/isolated-session.sh scripts/isolated-niri-run.sh --command \
  /usr/bin/python3 ../lab-ipc/host.py managed <fresh-outdir>
#   compat 同命令（旧版原生二进制在当前 Quick 宿主下回归）
```

## 验收结果

- **C1 保真合并（隔离桶 46/46 全通过）**：`settings` 夹具含 10 域、未知顶层/嵌套 key、`unknownBig = 1234567890123456789`、实例键 `widgetInstanceSettings["brightness:0"]`、`widgetInstanceSettings["unknown:9"]`。连续 5 次 `--config-set`（`bar.height=52`、`appearance.colorScheme="light"`、`brightness:0.levelReadout=false`、新增 `controls.volumeStep=0.08`、新增 `newTopLevel`）后：顶层 key 顺序保持原顺序且新 key 追加末尾；`bar` 内字段顺序保持，`unknownBarKey` 保留，`height` 原地更新；嵌套未知对象/实例键/ `unknownClock` 保留；大整数在文件中仍为 `1234567890123456789`（非浮点）；目标文件保留原 `0640` 权限。`layout` 夹具含 `unknownTop`/`legacySections`、`layoutModel.unknownModelField`、4 条 `widgets`（其中两条重复 `instanceKey="clock:0"`，一条禁用）、未知字段与禁用未知控件。`--config-set layout layoutModel.widgets[2].enabled false` 与 `layoutModel.added="yes"` 后：数组顺序与重复 `instanceKey` 完全保留、`unknownWidgetField`/`dup`/`legacySections` 保留、`widgets[2]` 更新、新增字段追加。`launcher` 夹具含未知对象与数组，`railExpanded=false` 后其余字段/顺序不变。备份：每次写入生成递增 `backups/<file>.vNNNN.bak`（0600），`v0001.bak` 与原文件字节逐一相等，`v0002.bak` 等于第一次写入后的内容；`--inspect-config` 读取合并结果正常（`layoutValid=true`、`unsupported=0`）。
- **C2 原子与失败**：7 类非法输入（`bar..height`、非法 JSON、未闭合字符串、数组越界 `widgets[99]`、`widgets[0][0]` 类型不匹配、空路径、未知文件）均退出码 **2**、stderr `config-store: <file>: <reason>`，目标字节不变且无临时文件；备份目录被普通文件占据时退出 **1**（`backup failed`）、目标不变、无 `.afloat-config-*` 残留；把桶目录设为只读（备份子目录仍可写）使备份成功后临时文件创建失败，退出 **1**（`write failed`）、目标保持原字节、无临时文件残留（已生成的备份保留）；符号链接目标与目录目标分别以 `symlink refused` / `not a regular file` 拒绝且链接/目标未动；外部进程持有 `.config-write.lock` 时 CLI 阻塞至释放（0.7 s 内仍在运行）后成功写入；两个并发 `--config-set` 写不同字段均返回 0 且最终两个字段都在；12 次连续写入后备份仅保留最新 10 份（`v0003..v0012`）。
- **C3 隔离实拍与回读**：私有桶种子 `settings`（dark / wallB / faithful / height 48）、自定义 `layout`（左侧 launcher+media、中央 workspaces+clock、右侧 volume+brightness+notifications，含一条禁用重复 `clock:0` 与未知顶层）与 `launcher`（`railExpanded=true`）：
  - 启动 `--shell`：`01-before.png` 为暗色 48px 顶栏，中央时钟可见；
  - 退出后经 `--config-set` 写入 `bar.height=64`、`appearance.colorScheme="light"`、`layoutModel.widgets[3].enabled=false`、`railExpanded=false`，`--inspect-config` 返回 `height=64`、`railExpanded=false`、`sections=[["launcher","media"],["workspaces"],["volume","brightness","notifications"]]`；重启 `--shell` 后 `02-after.png` 为浅色 64px 顶栏、时钟消失；打开 launcher 的 `03-after-launcher.png` 显示侧栏收起（仅图标窄栏）；
  - 再经 `--config-set` 回滚 `height=48`、`colorScheme="dark"`、`widgets[3].enabled=true`、`railExpanded=true`，`--inspect-config` 回到 `height=48`、`railExpanded=true`、中央 `clock` 恢复；重启后 `04-rollback.png` 与基线一致（暗色 48px + 时钟）；
  - 全程 `layout.json` 仍保留两条重复 `clock:0` 与未知顶层字段，`settings`/`launcher` 未知 key 保留；`backups/` 中 `v0001.bak` 均与种子原字节一致。
- **C4 门禁/兼容/隔离**：`meson compile -C ../neon-build/build -j 2` 退出码 0；`bash scripts/check-theme-tokens.sh` 退出码 0；`python3 scripts/native-inventory.py | cmp - .specs/native-migration-inventory.md` 退出码 0。新二进制托管真实 Quick 宿主（`lab-ipc/host.py managed`）16/16 通过、`reject` 0、会话内 `scripts/check-shell.sh --all` 退出码 **0**（`no QML errors, no service failures`，478 条环境行忽略）；旧版 `1a72bba6` 兼容回归 3/3、`reject` 0、gate 退出码 **0**（469 条环境行忽略）。未触碰日用入口、真实配置桶、`lock-test.qml` 或宿主机硬件；未新增自动化测试。完整 trace 见 [`config-store.txt`](config-store.txt)。

![配置合并写入器：写入前 / 写入后重启 / launcher rail 收起 / 回滚](config-store.png)

上排左：种子桶启动（暗色 48px、中央时钟）；上排右：经 `--config-set` 写入并重启后（亮色 64px、`clock` 已禁用）；下排左：`railExpanded=false` 后打开 launcher（侧栏收起为图标窄栏）；下排右：经 `--config-set` 回滚并重启后恢复暗色 48px 与中央时钟。
