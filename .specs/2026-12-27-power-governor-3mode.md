# 电源治理三档模式（自动 / 省电 / 高性能）— 2026-12-27

## 背景

本机 ThinkBook（AMD APU）现有自制电源治理：`/usr/libexec/apu-ac-cap.sh` + D-Bus watcher
（`apu-ac-cap-watcher.py`，systemd 服务 `apu-ac-cap-watcher.service`）+ udev 规则 +
开机 oneshot（`apu-ac-cap.service`）。行为：插电→PPD performance + 满频 + 默认调参；
电池→PPD power-saver + 800MHz 上限 + 深度省电（ABM/DPM/ASPM/sysctl）。
手动覆盖文件 `/run/apu-ac-cap-mode`（battery/ac）为临时方案，本次升级取代。

afloat（native C++ shell）电池页已有 PPD 档位三按钮（节能/平衡/性能，直接 busctl 写
ActiveProfile），与 watcher 冲突（~1.5s 内被纠正）。本次改为三档治理模式按钮。

## 目标形态

三档治理模式，档位概念上移到治理层，PPD 档位成为治理层的执行结果：

| 模式 | 行为 |
|------|------|
| `auto` | 插电→performance 全套；电池→power-saver 全套（现行为） |
| `performance` | 强制 performance 全套，插拔电不变，直到切回 |
| `power-saver` | 强制 power-saver 全套（含 800MHz/ABM/DPM/ASPM/sysctl），插拔电不变 |

- **模式状态文件**：`/home/Sighthesia/.local/state/apu-ac-cap/mode`，内容
  `auto|performance|power-saver`，**用户可写**（shell/CLI 免授权切换）。
- **重启回自动**（可配置）：watcher 启动时若 `/run/apu-ac-cap-session` 标记不存在（=新开机），
  读取 `/home/Sighthesia/.config/apu-ac-cap/reboot-reset`（`on`/缺省=复位 `auto`，
  `off`=保留当前模式）并建标记；标记存在（=watcher 崩溃重启）始终保留当前模式。
  切换命令：`apu-mode reboot-reset [on|off]`；afloat 电池页有同名开关。
- **即时生效**：watcher 用 `Gio.FileMonitor` 监听模式文件，变更后 0.5s 应用。
  写入必须是 truncate 写（`printf %s >` / QFile truncate），**不得 rename 原子替换**
  （会换 inode 导致监听失效）。
- **脚本取值优先级**：显式参数（`auto|performance|power-saver`，兼容旧 `cap`/`max`）
  > 模式文件 > ACAD sysfs。无效内容按 `auto`。
- **CLI**：`~/.local/bin/apu-mode`（`apu-mode [auto|performance|power-saver|status]`）。
  watcher 存活时仅写文件；watcher 不活跃时回退 `pkexec /usr/libexec/apu-ac-cap.sh <mode>`。
- **afloat UI**：电池页三按钮改为 自动/高性能/省电（选中态按治理模式），保留当前生效
  PPD 档位文本（节能/性能/平衡）。UI 仅写模式文件，不直接写 PPD。
- **不变**：udev 规则、`apu-ac-cap.service`、`amd-boost-fix`、ryzenadj Tctl=85 随每次
  应用重下发、check-first 幂等、`sleep 1` 等 PPD 落定再写频率上限的顺序。

## 硬约束

- H1: 一切提权走 pkexec；模式切换日常路径不得需要密码。
- H2: watcher/脚本以 root 运行且无 `$HOME`，模式文件路径硬编码
  `/home/Sighthesia/.local/state/apu-ac-cap/mode`（与脚本内其余硬编码路径一致）。
- H3: watcher 创建/重置模式文件须 chown 为用户（uid/gid 取 `stat /home/Sighthesia`），
  权限 0644，保证用户可写。
- H4: 不改动 udev 规则与三个 systemd 单元文件；本轮**不构建、不部署** afloat
  （仅改源码并 commit）。
- H5: 电池侧行为不得回归（沿用既有 power-saver 分支参数，800000 上限一处定义）。

## AC 验收

- AC-1: `apu-mode status` 正确显示 模式/生效 PPD 档/电源状态/CPU 上限。
- AC-2: `apu-mode power-saver`（插电）≤3s 后：PPD=power-saver、policy* scaling_max_freq
  =800000、ABM=2、DPM=low、ASPM=powersupersave、dirty_writeback_centisecs=1500；期间
  watcher 不抢回。
- AC-3: `apu-mode performance`（插电）恢复：PPD=performance、上限=cpuinfo_max_freq、
  ABM=0、DPM=auto、ASPM=default、dirty_writeback=500。
- AC-4: `apu-mode auto`（插电）等效 AC-3 终态。
- AC-5: 删除 `/run/apu-ac-cap-session` 后重启 watcher（模拟开机）→ 模式文件复位 auto；
  保留标记重启 watcher（模拟崩溃重启）→ 模式保留。
- AC-5b: `reboot-reset=off` 时新开机（无标记）保留当前模式；`on`/缺省复位 auto；
  `apu-mode reboot-reset [on|off]` 读写该设置且 `apu-mode status` 显示 `reboot:` 行；
  afloat 电池页「重启保留电源模式」开关写同一文件。
- AC-6: afloat 源码改动仅限 `native/device_state.h`、`native/devices.{h,cpp}`、
  `native/controls.cpp`（快捷控制面板同一排按钮）、`native/right_sidebar_pages.cpp`，
  沿用既有模式/命名，编译留待后续；Conventional Commit。
- AC-7: `~/.agents/local-config.md` 第 54 项更新登记。
