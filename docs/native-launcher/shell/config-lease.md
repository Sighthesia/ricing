# 配置单写者租约与启动器 rail 写回验证记录

对应规格：[`.specs/native-config-lease.md`](../../../.specs/native-config-lease.md)（AC-14 首个写入交接域：`launcher.json` 的 `railExpanded`）。

## 验证环境与命令

- 隔离 Niri/Xvfb（1280×800，1× 与 1.25×）、私有 D-Bus、完全隔离的 `HOME`/XDG；独立模式只写 `AFLOAT_STATE_DIR` 私有桶，托管模式写隔离会话的 `-c afloat` 私有桶；未触碰真实 `~/.config/afloat/*`、真实配置桶、日用启动入口、`lock-test.qml` 或宿主机硬件。
- 仅修改 `native/{apps.h,panel.cpp,main.cpp,bridge.h}` 与 `services/{NativeBridge.qml,LauncherService.qml}`；`settings.json` / `layout.json` 仍由 Quick 唯一写，`scripts/afloat-ipc`、`scripts/afloat-session` 与默认入口未改。
- 实验室脚本位于 `../lab-lease/`（`lease_lab.py`、`sheet.py`，未入库）：种子 `launcher.json` 为带未知顶层/嵌套 key 的 `{"railExpanded":true,"unknownLauncher":{"keep":1},"order":["a","b"]}`；通过 `xdotool` 真实点击顶栏启动按钮与启动器侧栏收起/展开按钮，`grim` 截图并亲自查看。
- 全程未新增或运行任何自动化测试套件。

```bash
cd source && source ../env.sh && meson compile -C ../neon-build/build -j 2

# 独立 --shell：展开 → 收起写回 → 重启回读 → 展开写回
env PATH=/usr/bin:/bin:/usr/local/bin:$PATH \
  PYTHONPATH=/home/Sighthesia/.local/lib/python3.14/site-packages \
  AFLOAT_NATIVE=$(realpath ../neon-build/build/afloat-native) \
  scripts/isolated-session.sh scripts/isolated-niri-run.sh --command \
  /usr/bin/python3 ../lab-lease/lease_lab.py standalone <fresh-outdir>
# 1.25× 同上，前置 AFLOAT_LAB_SCALE=1.25

# 托管真实 Quick 宿主：config-lease:1 握手 → rail 合并写回 → stop 释放 + gate
env PATH=/usr/bin:/bin:/usr/local/bin:$PATH \
  PYTHONPATH=/home/Sighthesia/.local/lib/python3.14/site-packages \
  AFLOAT_NATIVE=$(realpath ../neon-build/build/afloat-native) \
  scripts/isolated-session.sh scripts/isolated-niri-run.sh --command \
  /usr/bin/python3 ../lab-lease/lease_lab.py managed <fresh-outdir>

# 旧版 1a72bba6 兼容回归（同一脚本，旧二进制）
env PATH=/usr/bin:/bin:/usr/local/bin:$PATH \
  PYTHONPATH=/home/Sighthesia/.local/lib/python3.14/site-packages \
  AFLOAT_NATIVE=$(realpath ../artifacts/launcher-1a72bba6/afloat-native) \
  scripts/isolated-session.sh scripts/isolated-niri-run.sh --command \
  /usr/bin/python3 ../lab-lease/lease_lab.py compat <fresh-outdir>
```

## 验收结果

- **C1 独立写回（6/6）**：`--shell` 打开启动器为展开态（170px 侧栏 + 文字标签）；点击收起后 native trace `event=rail_write ok=1 created=0 backup=1`，`launcher.json` 变为 `railExpanded=false` 且 `unknownLauncher`/`order` 与 key 顺序保留，`backups/launcher.json.v0001.bak` 与种子字节相同；重启后再次打开启动器仍为 70px 图标窄栏（`ConfigSnapshot::readRail()` 回读）；点击展开后 `railExpanded=true`、未知 key 保留并新增 `v0002.bak`。1.25× 分数缩放同脚本 **6/6** 通过。
- **C2 托管租约（8/8）**：真实 Quick 宿主日志依次出现 `[native] mounted desktop v1 1`、`[native] config lease granted 1`、`[native] palette subscribed 1`；native 日志 `event=config_lease granted=1`。点击 rail 收起/展开各产生 `event=rail_write ok=1 created=0 backup=1`，`launcher.json` 由 Native 合并写回（`railExpanded` 更新，`unknownLauncher`/`order` 与 key 顺序保留），首写 `v0001.bak` 等于种子字节；Quick `reject` 计数 **0**。经 `qs ipc -c afloat call native stop` 停止子进程后宿主日志出现 `[native] config lease released 1`，桌面恢复 Quick 顶栏；会话内 `scripts/check-shell.sh --all` 退出码 **0**（`no QML errors, no service failures`，479 条环境行忽略）。
- **C3 旧版兼容（4/4）**：旧版 `1a72bba6` 二进制不输出 `config-lease:1`，宿主日志无租约授予；点击 rail 后 Quick 仍按旧路径写回 `{"railExpanded":false}`（即旧行为，不复刻合并保真）；`reject` 计数 **0**，gate 退出码 **0**（469 条环境行忽略）。
- **C4 门禁**：`meson compile -C ../neon-build/build -j 2` 退出码 0；`bash scripts/check-theme-tokens.sh` 退出码 0；`python3 scripts/native-inventory.py | cmp - .specs/native-migration-inventory.md` 退出码 0；`git diff --check` 退出码 0。

![配置单写者租约与 rail 写回：独立展开/收起/重启回读/再展开，托管授予/合并写回/释放，旧版兼容](config-lease.png)

上两行：独立 `--shell` 从种子展开 → 收起（Native 合并写回）→ 重启后仍收起 → 再展开（v0002 备份）。下两行：托管真实 Quick 宿主授予租约后展开 → Native 合并写回收起 → `native stop` 释放后 Quick 恢复 → 旧版 `1a72bba6` 兼容仍由 Quick 旧路径写回。完整 trace 见 [`config-lease.txt`](config-lease.txt)。
