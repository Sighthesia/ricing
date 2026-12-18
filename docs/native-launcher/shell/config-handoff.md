# settings.json / layout.json 写入交接与监听暂停/恢复验证记录

对应规格：[`.specs/native-config-handoff.md`](../../../.specs/native-config-handoff.md)（AC-14 写入交接扩展：在 [config-lease.md](config-lease.md) 的 `launcher.json` 单域租约之上扩展到 `settings.json` 与 `layout.json`）。

## 验证环境与命令

- 隔离 Niri/Xvfb（1280×800，1×）、私有 D-Bus、完全隔离的 `HOME`/XDG 与 `-c afloat` 私有配置桶；未触碰真实 `~/.config/afloat/*`、真实配置桶、日用启动入口、`lock-test.qml` 或宿主机硬件。
- 修改 `native/{apps.h,apps.cpp,config_store.h,config_store.cpp,config_lease.h,config_lease.cpp,layout_edit.h,layout_edit.cpp,controls.h,controls.cpp,panel.h,preferences.cpp,main.cpp,meson.build}` 与 `services/{NativePreferences.js,SettingsService.qml,BarLayoutService.qml,NativeBridge.qml}`。`scripts/afloat-ipc` 默认后端、`scripts/afloat-session` 与默认入口未改。
- 实验室脚本位于 `../lab-handoff/`（`lab.py`、`sheet.py`，未入库）。种子 `settings.json` 为 Quick 完整默认域 + 末尾未知顶层 `unknownTopLevel` / 大整数 `1234567890123456789`；种子 `layout.json` 为 v1 `layoutModel.widgets`（10 个可见组件 + 禁用 `divider:0`）+ `unknownModelField` / `unknownEntryField` / `unknownTopLayout`。`xdotool` 真实键入筛选、方向键调整、右键顶栏组件与点击菜单项，`grim` 截图并逐张查看。
- 全程未新增或运行任何自动化测试套件。

```bash
cd source && source ../env.sh && meson compile -C ../neon-build/build -j 2

# 托管真实 Quick 宿主：设置直写、外部写回读、布局移动/分区移动、移除旧路径
env PATH=/usr/bin:/bin:/usr/local/bin:$PATH \
  PYTHONPATH=/home/Sighthesia/.local/lib/python3.14/site-packages \
  AFLOAT_NATIVE=$(realpath ../neon-build/build/afloat-native) \
  scripts/isolated-session.sh scripts/isolated-niri-run.sh --command \
  /usr/bin/python3 ../lab-handoff/lab.py managed <fresh-outdir>

# 超时演练：SIGSTOP Quick 后 Native 800ms 放弃、SIGCONT 迟到授予释放、恢复再写成功
env ... AFLOAT_NATIVE=$(realpath ../neon-build/build/afloat-native) \
  scripts/isolated-session.sh scripts/isolated-niri-run.sh --command \
  /usr/bin/python3 ../lab-handoff/lab.py timeout <fresh-outdir>

# 旧版 1a72bba6 兼容回归（同一脚本，旧二进制）
env ... AFLOAT_NATIVE=$(realpath ../artifacts/launcher-1a72bba6/afloat-native) \
  scripts/isolated-session.sh scripts/isolated-niri-run.sh --command \
  /usr/bin/python3 ../lab-handoff/lab.py compat <fresh-outdir>
```

## 验收结果

- **A/B 托管真实 Quick 宿主（17/17）**：
  - 能力握手：宿主日志 `[native] config lease v2 ready 1`，Native trace `event=config_lease_v2 ready=1`；Quick 启动不再改写含未知字段的 `settings.json` / `layout.json` 种子（A-00b / B-00）。
  - 设置直写：`qs ipc -c afloat call native preferences` 打开原生设置，搜索 `height`（48），`Down` 选中、`Right` 步进到 49。Native trace 依次为 `config_lease request domain=settings` → `preferences_adjust ... via=lease` → `config_lease granted domain=settings` → `config_write domain=settings ok=1 created=0 backup=1 row=33` → `config_lease released domain=settings`；Quick 日志 `[native] config lease granted settings 1` / `released settings 1`。`settings.json` 的 `bar.height=49`，`unknownTopLevel`、`hugeNumber` 与顶层 key 顺序保留，`backups/settings.json.v0001.bak` 与写前字节相同；随后设置页重绘为 49 并出现重置图标（03 实拍）。
  - 监听恢复：租约释放后经 `--config-set` 外部合并写 `bar.height=52`，Quick 监听读回并更新顶栏（05 实拍、A-05/A-06），未被旧内存覆盖。
  - 布局移动：右键顶栏时钟 →「向左移动」走 layout 租约（`request/granted/config_write ... action=move-left/released`），`layout.json` 中 `clock:0 order=4`、`settings:0 order=5`，条目数组顺序、禁用 `divider:0`、未知字段全部保留，`backups/layout.json.v0001.bak` 与写前一致；顶栏齿轮移到时钟右侧（07 实拍）。
  - 分区移动：右键时钟 →「移至下一分区」走 layout 租约（`action=move-section`），时钟变为 `section=left, order=3`，右区 5 项重编号 0..4，未知字段仍在；顶栏左区媒体后出现时钟（07c 实拍）。
  - 旧意图路径：右键齿轮「移除组件」不发 layout 租约日志，Quick `bar-context` 旧路径写回 `layout.json` 并移除 `settings:0`，顶栏右端齿轮消失（08/09 实拍、B-05）。
  - 全程宿主 `reject:` 计数 **0**；存活时 `scripts/check-shell.sh --all` 退出码 **0**（`no QML errors, no service failures`，478 条环境行忽略）。
- **C 超时演练（5/5）**：在设置页选中 height 行后 SIGSTOP Quick，按 `Right`：Native trace 出现 `config_lease request domain=settings` 后约 800 ms 记录 `config_lease timeout domain=settings`，无 `config_write`、`settings.json` 字节不变；SIGCONT 后迟到授予被记录为 `config_lease stale_grant domain=settings` 并释放，设置仍为 48（01 实拍）。再次按 `Right` 正常走完整租约流程写入 49（T-03）。gate 退出码 **0**、`reject` 0。
- **D 旧版 1a72bba6 兼容（6/6）**：旧二进制不发 `config-lease:2`，宿主日志无 v2 租约授予；`prefs:1` 快照未附 `path/json`（新字段只在 `prefs:2` 投影出现），搜索并 `Right` 后仍由 Quick 旧 `adjust:` 路径写 `settings.json` 到 49（Native trace `preferences_adjust revision=17 row=33 index=9`，无 `via=lease`；02 实拍仍为旧 3 页侧栏）。旧二进制启动不改写含未知字段的 `layout.json` 原始 widgets 模型（L-03）。gate 退出码 **0**、`reject` 0。注：`1a72bba6` 早于顶栏右键上下文菜单，其右键会打开 Quick 日历，因此旧 `bar-context` 路径由 B-05（新子进程移除组件）覆盖。
- **E 门禁**：`meson compile -C ../neon-build/build -j 2` 退出码 0；`bash scripts/check-theme-tokens.sh` 退出码 0；`python3 scripts/native-inventory.py | cmp - .specs/native-migration-inventory.md` 退出码 0；`git diff --check` 退出码 0。

![配置交接：设置租约直写、布局移动/分区移动、移除旧路径、超时放弃与旧版兼容](config-handoff.png)

上起：托管设置页经租约写入 height 49 → 布局向左移动时钟；移至下一分区时钟到左区 → 右键时钟菜单；移除组件走 Quick 旧路径 → 超时演练值保持 48；旧版 `1a72bba6` 兼容仍走 Quick `adjust:` → height 49 实际顶栏。完整 trace 见 [`config-handoff.txt`](config-handoff.txt)。

## 已知边界

- 租约按动作短时持有：从 `acquire` 到 `release` 期间 Quick 对同域的自身 `save()` 与文件监听暂停，释放后以磁盘文件为准 `reload()`；若窗口内 Quick 侧服务（自动明暗、壁纸等）改动 settings，该改动不落盘（规格第 5 节）。
- 原生设置中心首批直写白名单为 `bar.*`、`appearance.{panelOpacity,screenRoundedCorners,screenCornerRadius,flashGlowEnabled}`、`notifications.{dnd,maxVisible,position}`、`controls.{volumeStep,brightnessStep}`、`power.{lidScreenOff,chargeLimitPercent}`、`widgetSettings.{clock.showDate,clock.showDateWhenSimplified,activeWindow.showIcon,activeWindow.maxWidth}` 与 `widgetInstanceSettings.{brightness:0.levelReadout,volume:0.deviceReadout,network:0.showTraffic,battery:0.showStateLabel,media:0.minWidth}`。`text` 行、通知超时行（原投影值量纲与 int 属性不一致）、`colorScheme` 等联动主题/语言/壁纸字段继续走 Quick `adjust:` / `edit:`。
- 布局交接仅覆盖 `move-left` / `move-right` / `move-section`；`remove`、`layout-mode`、`shell-settings` 仍走 `bar-context:`。legacy `left/center/right` 布局在 Quick 启动时即被归一化写回，运行期 Native 预检不通过会退回旧意图路径，未单独实拍该分支；`denied` 路径由 Quick 就绪判定与重试定时器守卫，未在真实宿主中强制触发。
- `BarLayoutService.qml` 的 `onLoaded` 仅在缺失新建或 legacy 迁移时写回；已是 `widgets` 格式的 `layout.json` 在 Quick 启动/`reload()` 时保持原字节，避免自动规范化丢弃未知字段（B-00 / B-02 / L-03）。
