# 区域 2 · 原生 IPC v2 与独立控制面（AC-15 IPC 部分）

> **状态**：已实现并验收，证据见 [`docs/native-launcher/shell/ipc-standalone.md`](../docs/native-launcher/shell/ipc-standalone.md)（I1–I4 通过：独立 60/60、无音频 4/4、纯启动器 9/9、旧版服务器 4/4、托管 16/16、旧版兼容 3/3，托管与旧版 `check-shell.sh --all` 均退出码 0、零 `reject`）。补齐 [native-config-writer-ipc-prep.md](native-config-writer-ipc-prep.md) 第 4–5 节中独立模式的 IPC 缺口：为原生 IPC 增加带参数/回执的 `v2` 帧，接通媒体、音量、亮度与全屏诊断路由到既有独立后端，并封堵托管模式下绕过 `managed-by-quick` 拦截的旧式裸 datagram 旁路。**不切换 `scripts/afloat-ipc` 默认后端、不改 `scripts/afloat-session` 登录入口、不触碰配置写入权、锁屏或日用入口**；独立模式仍通过显式 `AFLOAT_IPC_BACKEND=native` + 绝对 `AFLOAT_NATIVE` 验证。

## 1. 协议契约

| 项目 | 现状（v1） | 本包（v1 + v2） |
| --- | --- | --- |
| 请求帧 | `v1 <pid> <target> <method>`（≤256 字节，无参数） | v1 不变；新增 `v2 <pid> <target> <method> [arg]`（≤1024 字节）：`target`/`method` 单 token，参数为 1 个可打印 ASCII token（≤64 字节，不含空白/控制字符）；多余参数或空 token 拒绝 |
| 回执帧 | `v1 <pid> ok` / `ok <payload>` / `error <code>`，前缀回显 `<version> <pid> ` | 按请求版本回显前缀（v1→`v1 <pid> `，v2→`v2 <pid> `）；错误码：`unsupported`、`version`、`managed-by-quick`、`invalid-argument`、`unavailable`；未知版本保持旧服务器 `v1 <pid> error version` 行为 |
| 客户端 | `afloat-native-ipc TARGET METHOD`，严格 2 个参数，退出码 64/69/74/75/76 | `afloat-native-ipc TARGET METHOD [ARG]`；无参数仍发 v1（与旧服务器/旧宿主兼容），带 1 个参数发 v2（v1 包仍限 256 字节，v2 ≤1024）；收到旧服务器 `v1 <pid> error version` 时 stderr 打印 `server does not support v2 arguments` 并退出 76；其余退出码/回执语义不变 |
| 能力查询 | `native status` → `ok desktop\|launcher`；`native capabilities` → `ok v1 native.status native.capabilities <target.method...>`（托管时不含路由） | 格式不变；新路由按既有 `target.method` 形式追加；托管模式仍只列出 `native.status native.capabilities` |
| 托管拦截 | v1 路由返回 `error managed-by-quick`；**旧式无空格裸 datagram 绕过 `managed` 检查，仍触发 launcher/媒体动作** | v1/v2 全部路由在托管下返回 `error managed-by-quick`（查询除外）；旧式裸 datagram 在托管模式下被丢弃并 trace（不再执行 `launch`/`command`/`quit`）；独立模式行为不变 |
| trace | `event=ipc command=<method> transport=v1`（launcher/island）；旧式 `<target> <cmd>` 裸命令；服务命令 `command=<cmd>` | launcher/island 保留原格式 `command=<method> transport=v1`；新路由 `command=<target>.<method> transport=v1\|v2`；音量加 `event=volume_request percent=<n> source=ipc` / `muted=<0\|1> source=ipc`；托管拦截 `event=ipc transport=legacy managed=1 ignored`；不输出敏感内容/参数原文 |

## 2. 路由表（21 条：既有 8 + 新增 13）

| 目标 | 方法 | 参数 | 独立模式行为（`--shell`） | 托管模式 |
| --- | --- | --- | --- | --- |
| launcher / island | 既有 8 条 | 无 | 不变（`launch`） | `error managed-by-quick` |
| MediaService | `playPause` / `previous` / `next` | 无 | `Controls::command` 本地 MPRIS 动作（异步，立即 `ok`） | `error managed-by-quick` |
| MediaService | `debugState` | 无 | `ok <JSON>`：`{"backend":"native","active":<selected key>,"pinned":"","players":[{"key":…,"title":…,"playing":<bool>}]}`；字符串字段截断到 128 字节，UTF-8 非法字节替换；`ok` 载荷上限受回执缓冲 4096 字节保护 | `error managed-by-quick` |
| VolumeService | `stepVolumeUp` / `stepVolumeDown` | 无 | 以 `controls.config.volumeStep`（百分比整数）为步长：`fraction = clamp(sink.volume/100 + (±step/100), 0, 1)`，写回 `round(fraction*100)%`；与 Quick IPC 一致在设置音量时解除输出静音；无活跃输出 `error unavailable` | `error managed-by-quick` |
| VolumeService | `setSinkVolume <delta>` | real（有符号 0..1 比例增量） | 语义同 Quick `setSinkVolume(Math.min(1.0, root.sinkVolume + volume))`：`next = clamp(sink.volume/100 + delta, 0, 1)`；写前解除静音；无效/非有限数值 `error invalid-argument`；无输出 `error unavailable` | `error managed-by-quick` |
| VolumeService | `toggleSinkMute` | 无 | 切换活跃输出静音；无输出 `error unavailable` | `error managed-by-quick` |
| VolumeService | `toggleSourceMute` | 无 | 切换活跃输入静音；无活跃输入 `error unavailable` | `error managed-by-quick` |
| BrightnessService | `stepBrightnessUp` / `stepBrightnessDown` | 无 | 当前亮度取 `controls.devices.brightness.percent`（未知回退 `status.brightness`，再回退 100%）；`fraction = clamp(cur/100 ± config.brightnessStep/100, 0.01, 1.0)`；`controls.setBrightnessPercent(round(fraction*100))`（内部 clamps 1..100，独立后端调用 `Devices::setBrightness` 并 trace `brightness_request`） | `error managed-by-quick` |
| BrightnessService | `setBrightness <delta>` | real（有符号 0..1 比例增量） | 同 Quick：当前 + delta，clamp 0.01..1.0，取整百分比后走同一写入路径；无效/非有限数值 `error invalid-argument` | `error managed-by-quick` |
| debugFullscreenBar | `state` | 无 | `ok <JSON>`：`{"enabled":<bool>,"outputs":{"<output>":{"fullscreen":<bool>,"pinned":<bool>}}}`，取自当前顶栏全屏状态表（独立模式通常为空对象、enabled=true）；只读诊断 | `error managed-by-quick` |

- 音量命令在 `audio` 为空时按 `show(Volume)` 同路径懒创建 `Audio`（下一轮 poll 自动加入 `audio->fd`），不要求顶栏存在音量组件；无 `barHost`（纯启动器模式）的新路由返回 `error unavailable`。
- 亮度命令不依赖亮度设备可用性（优化更新与 Quick `brightnessctl` 乐观写入一致），实际失败仍由 `Devices` 的 `brightnessReason`/回读体现在 UI 与后续设备快照。
- 未纳入本包（保持 `error unsupported` 并记录为后续）：`LidService`（需要 `settings.json` 写入权与 `power.lidScreenOff` 持久化）、`lock`（M8）、`native preferences/start/stop`（托管生命周期与设置快照所有权）、`settings` 诊断组（Quick 专属调试状态）、`launcher classic/chrome/iconStats`（classic 迁移期与显示池诊断）。

## 3. 实现要点

- `native/ipc_protocol.h`：`Route{target, method, takesArgument, launch}` 路由表（原 8 条顺序在前、新 13 条追加）；`Request{version,target,method,argument,route}`；`ipc::reply(packet, managed, bar, invoke)` 解析 v1/v2、校验 token/参数长度与可打印 ASCII、处理 `native status/capabilities`、托管拦截并把路由交给回调；`invoke(req)` 返回 `ok`/`ok <payload>`/`error <code>`。`Endpoint::receive` 缓冲 1024 字节，无空格 datagram 仍作为旧式裸命令返回，其余经 `ipc::reply` 回执。
- `native/ipc_client.cpp`：`TARGET METHOD [ARG]`；无参发 v1、有参发 v2；v2 回执缓冲 4096；旧服务器 `v1 <pid> error version` 明确报错；退出码 64/69/74/75/76 不变。
- `native/main.cpp`：`serve()` 内 `handleIpc(request)` 回调（launcher/island → `launch`，媒体 → `Controls::command`/`media->players`，音量 → 懒创建 `Audio` + `setVolume/setMuted`，亮度 → `setBrightnessPercent`，全屏诊断 → `outputFullscreen`/`fullscreenAutoHide`）；旧式裸命令在托管模式统一忽略并 trace，在独立模式保持原 `launch`/`serviceCommands` 分发。
- 不改 `scripts/afloat-ipc`（`AFLOAT_IPC_BACKEND=native` 分支原有参数透传已可用）；不改任何 QML/组件声明（`native-inventory` 不变）。

## 4. 验收与门禁

1. 隔离 Niri/Xvfb（1280×800，1×）私有会话 + 私有 PipeWire（`scripts/native-lab/controls-session.sh`）+ 私有 MPRIS 桩 + `PATH` 前置 `brightnessctl` 假桩实拍并亲自看图：
   - I1 帧与兼容：新客户端无参 `native status`（`desktop`/`launcher`）、`launcher toggle` 打开/关闭启动器（v1 回执 `ok`）；带参 `VolumeService setSinkVolume 0.1` 走 v2 回执 `ok`；原始 socket 注入 v1 新路由、v2 参数路由、未知路由/参数缺失/非法 real（`error invalid-argument`）、超长/空 token；新客户端对旧版 `1a72bba6` 服务器发 v2 得到明确错误与退出码 76；旧式 v1 客户端（原始 socket 注入 `v1 <pid> island toggle`）与新服务器互通；托管真实 Quick 宿主下 v1/v2 路由均 `error managed-by-quick`，旧式裸 datagram（`toggle`/`media`/`quit`）被忽略且无副作用（无 panel/overlay、子进程不退出、Quick 零 `reject`）。
   - I2 媒体与音量：私有 MPRIS 桩（Aurora Lane）下 `MediaService playPause/previous/next` 经 IPC 触发桩调用（`PlayPause paused/playing`、`Next track=2`、`Previous track=1`）与 `media_state`/`media_remote` 更新；`debugState` 返回含 `backend=native`、`active` 与 `players[]` 的 JSON；私有 PipeWire 中 `VolumeService stepVolumeUp/Down`、`setSinkVolume -0.02/0.05`（含下限/上限 clamp 与静音解除）、`toggleSinkMute`、`toggleSourceMute` 以 `pactl get-sink-volume studio`/`get-sink-mute`/`get-source-mute mic` 回读核对；打开音量弹层截图确认滑块与顶栏音量档位一致；无音频服务/无 `barHost` 时 `error unavailable`。
   - I3 亮度与全屏诊断：`brightnessctl` 假桩记录调用序列并回读当前百分比；`BrightnessService stepBrightnessUp/Down`、`setBrightness 0.1`、下限（<1% clamp 到 1%）以假桩与顶栏亮度读数/弹层截图核对；无效 real → `error invalid-argument`；`debugFullscreenBar state` 返回 JSON；纯启动器模式控制路由 `error unavailable`。
   - I4 门禁与旧版：`meson compile -C ../neon-build/build -j 2` 退出码 0；`bash scripts/check-theme-tokens.sh`、`python3 scripts/native-inventory.py | cmp - .specs/native-migration-inventory.md` 通过；真实 Quick 宿主（新二进制）会话内 `scripts/check-shell.sh --all` 退出码 0、零 `reject`；旧版 `1a72bba6` 二进制同宿主兼容回归退出码 0（新宿主不发送新协议；旧二进制不感知新路由，无回归）；全程隔离 `HOME`/XDG/私有总线，不触碰日用入口、`lock-test.qml`、真实 `~/.config/afloat/*`、宿主机硬件/音频；不新增自动化测试套件。
2. 证据落盘 `docs/native-launcher/shell/ipc-standalone.{md,txt,png}` 并更新 `docs/native-launcher/shell/README.md` 索引。

## 5. 边界与后续

- 不做 `scripts/afloat-ipc` 默认路由切换，不修改 `afloat-session`/`binds.kdl`/`misc.kdl`/`Afloat/Native/mode`；改设置/配置写入权仍归区域 2 的配置单写入者包。
- `native capabilities` 继续以 `v1` 前缀列出兼容方法；v2 仅作为带参请求版本，旧客户端不发 v2、新客户端无参回退 v1，形成双向兼容。
- 独立模式中 `stepVolumeUp` 以 100% 为上限（与 Quick IPC 的 `Math.min(1.0, …)` 一致），而面板滚轮/滑条仍可到 150% 增益；`debugState` 字段为原生自身快照（`backend` 字段），不推断 Quick 的 lyric 仲裁 `track/activity`。
