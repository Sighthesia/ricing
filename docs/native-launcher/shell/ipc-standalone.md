# 独立模式 IPC v2 与原生控制面验证记录

对应规格：[`.specs/native-ipc-standalone.md`](../../../.specs/native-ipc-standalone.md)（AC-15 IPC 部分）。

## 验证环境与命令

- 隔离 Niri/Xvfb（1280×800，1×）、私有 D-Bus、完全隔离的 `HOME`/XDG/缓存与 `AFLOAT_STATE_DIR`；不触碰宿主机硬件/音频、真实 `~/.config/afloat/*`、日用启动入口（`qs -c afloat`、`binds.kdl`、`misc.kdl`、`Afloat/Native/mode`）或 `lock-test.qml`。
- 独立全量场景经 `scripts/native-lab/controls-session.sh` 启动私有 PipeWire：两个 `module-null-sink`（`studio` 62% 为默认输出、`headset` 38%）、`mic` 回环输入与一个 `Player` 播放流；未接触真实声音服务。
- 私有 MPRIS 桩 `../lab-ipc/mpris.py`（未入库）在会话总线提供 `org.mpris.MediaPlayer2.lab`（首曲 `Aurora Lane`，下一首 `Paper Moons`，切歌/暂停会推进状态并记录 `PlayPause/Next/Previous` 调用）。
- `$XDG_RUNTIME_DIR/mock-bin` 假桩（`PATH` 前置）：`brightnessctl -m` 读取 `$XDG_RUNTIME_DIR/bright-state`（初始 53%），`brightnessctl set N%` 写入状态并追加到 `mock-calls.log`；`upower`/`nmcli`/`bluetoothctl`/`systemd-inhibit` 返回失败，避免命中宿主机设备。
- 临时实验室脚本 `../lab-ipc/`（未入库）：`ipc_lab.py` 覆盖 `standalone`、`noaudio`、`launcher`、`oldserver` 四个场景（直接通过 Unix datagram 注入原始帧/旧式裸命令，并用 `afloat-native-ipc` 客户端与 `scripts/afloat-ipc` 显式 `AFLOAT_IPC_BACKEND=native` 调用）；`host.py` 经真实 Quick 宿主（`qs -c afloat` + `AFLOAT_NATIVE_MODE=desktop`）覆盖 `managed` 与 `compat`；`sheet.py` 拼图。
- 全程未新增或运行任何自动化测试套件；`scripts/afloat-ipc` 默认 `quick` 后端未改动。

```bash
cd source && source ../env.sh && meson compile -C ../neon-build/build -j 2

# 独立 --shell（I1/I2/I3，私有 D-Bus + 私有 PipeWire + MPRIS/亮度假桩）
env PATH=/usr/bin:/bin:/usr/local/bin:$PATH \
  PYTHONPATH=/home/Sighthesia/.local/lib/python3.14/site-packages \
  AFLOAT_NATIVE=$(realpath ../neon-build/build/afloat-native) \
  scripts/isolated-session.sh scripts/isolated-niri-run.sh --command \
  scripts/native-lab/controls-session.sh /usr/bin/python3 ../lab-ipc/ipc_lab.py standalone <fresh-outdir>

# 无音频服务 / 纯启动器模式 / 旧版服务器
env PATH=/usr/bin:/bin:/usr/local/bin:$PATH \
  PYTHONPATH=/home/Sighthesia/.local/lib/python3.14/site-packages \
  AFLOAT_NATIVE=$(realpath ../neon-build/build/afloat-native) \
  scripts/isolated-session.sh scripts/isolated-niri-run.sh --command \
  /usr/bin/python3 ../lab-ipc/ipc_lab.py noaudio <fresh-outdir>
#   另两场景同上：launcher、oldserver（oldserver 以 artifacts/launcher-1a72bba6 为服务器、新客户端发起 v2）

# 托管真实 Quick 宿主（v1/v2 路由拦截、旧式裸 datagram 忽略、check-shell gate）
env PATH=/usr/bin:/bin:/usr/local/bin:$PATH \
  PYTHONPATH=/home/Sighthesia/.local/lib/python3.14/site-packages \
  AFLOAT_NATIVE=$(realpath ../neon-build/build/afloat-native) \
  scripts/isolated-session.sh scripts/isolated-niri-run.sh --command \
  /usr/bin/python3 ../lab-ipc/host.py managed <fresh-outdir>

# 旧版 1a72bba6 二进制在当前 Quick 宿主下的兼容回归（host.py compat 以旧二进制为 native 子进程）
env PATH=/usr/bin:/bin:/usr/local/bin:$PATH \
  PYTHONPATH=/home/Sighthesia/.local/lib/python3.14/site-packages \
  AFLOAT_NATIVE=$(realpath ../neon-build/build/afloat-native) \
  scripts/isolated-session.sh scripts/isolated-niri-run.sh --command \
  /usr/bin/python3 ../lab-ipc/host.py compat <fresh-outdir>
```

## 验收结果

- **I1 帧与兼容**：`standalone` 60/60、`launcher` 9/9、`oldserver` 4/4 项通过。`afloat-native-ipc native status` → `desktop`；`native capabilities` 输出 `v1 native.status native.capabilities` + 21 条 `target.method`（24 token）；原始 socket 注入 `v9` → `v1 <id> error version`，未知路由 → `error unsupported`，v1 带参数沿用旧行为 `error unsupported`，v1 `island toggle` 仍 `ok` 并打开 launcher 面板；v2 缺参/多余参/`nan`/非数字/65 字节参数 → `v2 <id> error invalid-argument`，空 token（尾随空格）→ `error unsupported`，>1024 字节 datagram 无回执且随后 `v2 native status` 与客户端仍正常；`afloat-native-ipc` 本地拒绝含空白或 >64 字节参数（退出码 64）。旧版 `1a72bba6` 客户端调用新服务器 `MediaService playPause` 仍成功；新客户端向旧版 `1a72bba6` 服务器发送 v2 得到 `v1 <pid> error version`，stderr 打印 `afloat-native-ipc: server does not support v2 arguments` 并退出 **76**，旧客户端随后仍可正常 `native status`。`scripts/afloat-ipc` 在显式 `AFLOAT_IPC_BACKEND=native` + 绝对 `AFLOAT_NATIVE` 下正确报告 `launcher` 并透传 v2 参数（无 barHost 返回 `error unavailable`）；默认后端未改。
- **I1 托管拦截**：`managed` 16/16 项通过。`[native] mounted desktop v1 1` 后新二进制回答 `native status` = `desktop`，`native capabilities` 只列 `v1 native.status native.capabilities`（不含独立路由）；`v1`/`v2` 的全部 9 个探针（MediaService/VolumeService/BrightnessService/debugFullscreenBar/launcher）均返回 `error managed-by-quick`；旧式裸 datagram `toggle`、`media`、`quit` 被丢弃并记录 3 条 `event=ipc transport=legacy managed=1 ignored`，子进程继续存活且无 `opening`/`panel_setup`/`music_overlay_open`/`popup_open` 副作用；Quick 宿主日志 `reject` 计数 **0**。
- **I2 媒体与音量**：`debugState` 返回 `{"active":"org.mpris.MediaPlayer2.lab","backend":"native","pinned":"","players":[{"key":"org.mpris.MediaPlayer2.lab","playing":true,"title":"Aurora Lane"}]}`。`MediaService playPause` → 桩记录 `PlayPause -> paused`/`playing` 且 `media_state` 同步；`next` → `call Next track=2 title=Paper Moons` 且 `debugState.title` 更新为 `Paper Moons`；`previous` → `Aurora Lane`。私有 PipeWire `pactl` 回读：初始 `studio` 62%；`stepVolumeUp` 67%、`stepVolumeDown` 62%；`setSinkVolume 0.1` 72%、`-0.02` 70%；`pactl set-sink-mute studio 1` 后 `setSinkVolume 0.05` 增至 75% 并解除静音；`toggleSinkMute`/`toggleSourceMute` 各自切换 `yes/no`；`setSinkVolume 5` clamp 到 100%、`-5` clamp 到 0%、`0.62` 恢复 62%；`volume_request` trace 对应 `percent=67/72/75 ... muted=0 source=ipc` 与 `muted=1`。音频弹层截图显示 Studio 62%、Headphones 38%、Microphone 100%、Player 100%，与 IPC 回读一致。`noaudio`（无声音服务）：`stepVolumeUp`/`toggleSinkMute`/`toggleSourceMute` 返回 `error unavailable`（退出码 76），`debugState` 仍返回空 `players: []`。
- **I3 亮度与全屏诊断**：初始假桩 53%；`stepBrightnessUp` → `set 58%`，`stepBrightnessDown` → `set 53%`，`setBrightness 0.1` → `set 63%`，`setBrightness -2` → 下限 clamp 至 `set 1%`，在 1% 再 `stepBrightnessDown` 仍 `set 1%`，`setBrightness 0.52` → `set 53%`；`setBrightness 1e` 返回 `error invalid-argument`。`debugFullscreenBar state` 返回 `{"enabled":true,"outputs":{}}`。亮度弹层截图为 `amdgpu_bl1 53%`，顶栏读数同步为 53%；trace 记录 `brightness_request percent=58/1 backend=standalone`。`launcher` 纯启动器模式下 `MediaService.playPause`、`VolumeService.stepVolumeUp`、`VolumeService.setSinkVolume 0.1`、`BrightnessService.setBrightness 0.1`、`debugFullscreenBar.state` 全部返回 `error unavailable`。
- **I4 门禁/旧版/隔离**：`meson compile -C ../neon-build/build -j 2` 退出码 0；`bash scripts/check-theme-tokens.sh` 退出码 0；`python3 scripts/native-inventory.py | cmp - .specs/native-migration-inventory.md` 退出码 0。新二进制托管真实宿主会话内 `scripts/check-shell.sh --all` 退出码 **0**（`no QML errors, no service failures`，478 条环境行忽略），`reject` 为 0；旧版 `1a72bba6` 兼容会话内 gate 退出码 **0**（468 条环境行忽略），`reject` 为 0。全程隔离 `HOME`/XDG/私有总线，未触碰日用入口与宿主机硬件，未新增自动化测试。完整 trace 与数据见 [`ipc-standalone.txt`](ipc-standalone.txt)。

![独立模式 IPC v2 与原生控制面：launcher、音量/亮度弹层回读、托管拦截与旧版兼容](ipc-standalone.png)

上排左：客户端 v1 `launcher toggle` 打开启动器面板；上排中：`VolumeService setSinkVolume 0.62` 后音频弹层回读 62%；上排右：`BrightnessService setBrightness 0.52` 后亮度弹层回读 53%。下排左：IPC 动作后的顶栏（媒体 / 亮度 53% / 音量静音态清除）；下排中：托管真实 Quick 宿主下旧式裸 `toggle`/`media`/`quit` 被忽略且无弹层、无退出；下排右：旧版 `1a72bba6` 在当前 Quick 宿主下正常渲染。
