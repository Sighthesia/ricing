# M4 · 独立模式（`--shell`）原生设备后端

衔接 [native-migration.md](native-migration.md) 工作包 D（AC-08 / AC-09 后端部分）与 [native-bar-devices.md](native-bar-devices.md)。为不依赖 Quick 的 `--shell` 独立模式补齐只读采样与控制回读的原生设备后端；**托管模式（`--managed-shell` / `--managed-launcher`）保持现有 `bar-devices:1` 单写入者链路不变**。

## 边界与架构

- **启用条件**：仅当 `!config.managed` 时，`Controls` 创建 `Devices` 并只消费它发布的 `DeviceState` 快照；`config.managed` 时不创建 `Devices`，`devices` 仍只由 `bar-devices:<JSON>` 经 `Controls::updateDevices` 写入。
- **线程模板**：严格沿用 `native/audio.cpp` / `native/tray.cpp` / `native/notices.cpp` 的 `eventfd + std::jthread + Snapshot + drain()`：
  - 后台 `std::jthread` worker 独占全部硬件读取、子进程与状态采集；
  - `ready` eventfd 通知 Wayland 线程有新快照，`wake` eventfd 接收 Wayland 线程的控制意图；
  - `Snapshot` 经互斥保护的单槽邮箱发布，Wayland 线程仅在 `Devices::drain()` 消费；
  - `fd` 注册进 `Controls::addPoll`，`Controls::dispatch` 调用 `drain()`，`Controls::tick` 检测 revision 变化并刷新弹层、失效顶栏。
- **不改变托管协议**：不新增宿主命令、不改 `bar-devices:` 字段语义、不新增 `settings.json` 写入者；独立模式的控制动作只作用于系统服务和本进程持有的会话资源（如合盖抑制子进程），退出时清理。
- **隔离安全**：所有外部命令经 `PATH` 解析，隔离验证在 `$XDG_RUNTIME_DIR/mock-bin` 提供 `brightnessctl` / `upower` / `nmcli` / `bluetoothctl` / `systemd-inhibit` 假桩，并在种子 `AFLOAT_STATE_DIR` 的私有 `layout.json`/`settings.json` 下启动独立 `--shell`；不触碰真实亮度、Wi-Fi、蓝牙、电源策略或日用启动入口。

## 分域映射

### 1. 亮度（brightnessctl / sysfs）

- 读：`brightnessctl -m`（`device,class,current,percentage%,max`），`percent = round(current / max * 100)`，`device` 取首列，`step` 来自 `BarSettings.brightnessStep`（`controls.brightnessStep`，1–25）。
- 回退：命令不可用/失败时只读 `/sys/class/backlight/*/{brightness,max_brightness}`；仍不可用 → `available=false` 并保留原因（如 `brightnessctl 不可用` / `未检测到背光设备` / stderr 摘要）。
- 写：`setBrightnessPercent`（拖动/点击滑条、顶栏滚轮）向 worker 入队 `brightnessctl set <pct>%`，命令有界超时；成功后立即回读，失败保留既有读数并在 `brightness.reason` 保留原因，绝不直接写宿主机 sysfs。

### 2. UPower / logind（电池与合盖抑制）

- 读：`upower -d` 解析电池块（`present`、`state`、`percentage`、`energy-rate`、`time to empty` / `time to full`）与线充块 `online`，映射为 `DeviceState::Battery`（`available/ready/percent/charging/full/pluggedIn/low/critical/rateW/timeSec`）。
- 回退：`upower -d` 不可用/超时/失败时只读 `/sys/class/power_supply/*`（`type`、`capacity`、`status`、`power_now` 或 `current_now*voltage_now`、`energy_now/energy_full`）推算同样字段；无电池时 `available=false` 并保留原因（`UPower 不可用且未检测到电池` 等）。
- 合盖抑制：`lidAvailable` 由 `/proc/acpi/button/lid/*/state` 只读探测；`lidEnabled` 反映本进程持有的 `systemd-inhibit --what=handle-lid-switch --mode=block ... sleep infinity` 子进程存活；`lid-toggle` 启停该子进程并在进程退出/启动失败时清除启用态、写回 `lidReason`；销毁时回收子进程。

### 3. NetworkManager（nmcli）

- 读：
  - `nmcli -t -f DEVICE,TYPE,STATE,CONNECTION device status` → 有线/无线设备可用性、连接态、`ethernetName`、当前设备；
  - `nmcli radio wifi` → `wifiEnabled`；
  - `nmcli -t -f IN-USE,SSID,SIGNAL,SECURITY device wifi list --rescan no` → 去重、按已连接优先 + 信号降序、上限 12 的 `networks`（`ssid/signal/connected/secured/saved`）；
  - `nmcli -t -f NAME,TYPE connection show` → `saved` 标记；
  - `nmcli -t -f IP4.ADDRESS device show <dev>` → 当前链路 `ip`（去 CIDR 前缀）。
- 写：`nmcli radio wifi on|off`、`nmcli device wifi rescan`、`nmcli device wifi connect <ssid>`、`nmcli device disconnect <dev>` / `nmcli connection down id <ssid>`；全部使用 `LC_ALL=C`、有界超时与进程组清理。
- 忙碌态与原因：扫描/连接中发布 `scanning` / `connecting` / `connectingTo` 中间快照；命令完成、失败或超时后立即清除忙碌态；失败原因按类别写入 `network.reason` 并保留（`无权限管理网络`、`NetworkManager 服务不可用`、`需要密码或凭据`、`找不到该网络`、`连接超时` 或 stderr 摘要）；读取失败同理解析并保持 `known=true` 降级态，成功后只清 read 原因、动作错误保留至下一次成功动作。

### 4. BlueZ（bluetoothctl）

- 读：`bluetoothctl show` 解析适配器可用/`Powered`/`Discovering`；启用时 `bluetoothctl devices` + 逐设备 `bluetoothctl info <addr>`（上限 12，按已连接、已配对、名称排序），解析 `Paired`、`Connected`、`Battery Percentage`；每 5 s 刷新设备详情，适配器状态每次轮询刷新。
- 写：`bluetoothctl power on|off`；`bluetoothctl --timeout 8 scan on` 由受管子进程执行，扫描窗口 8 s 内 `scanning=true`，失败/到期/关闭适配器时清进程与 `scanning`；`bluetoothctl connect <addr>` / `disconnect <addr>`，执行前发布 `busy=true` 中间快照，完成/失败/超时后清除 `busy`；失败原因写入 `bluetooth.reason`（`未检测到蓝牙适配器`、`蓝牙服务不可用`、`无权限管理蓝牙`、`蓝牙适配器未就绪`、`操作超时` 或 stderr 摘要）。
- 无适配器/服务不可用：`available=false` 且清空设备与扫描态，面板显示原因。

## 隔离验证与验收

隔离环境：`isolated-session.sh` + `isolated-niri-run.sh --command controls-session.sh`，私有 `XDG_RUNTIME_DIR` 下创建 `mock-bin/` 假桩与 `mock-state/` 状态文件，种子 `AFLOAT_STATE_DIR/{settings.json,layout.json}`（布局含 brightness/battery/network/bluetooth 组件）后直接启动 `afloat-native --shell`，用 `grim` 实拍并看图核验。

- [x] SD1 **激活隔离**：托管模式仍只消费 `bar-devices:`（不创建 `Devices`），旧版 `1a72bba6` 回归零回归；`--shell` 独立模式创建 `Devices` 且 `Devices::fd` 进入主 poll、`drain()` 更新快照。
- [x] SD2 **亮度**：独立面板显示 mock 读数，拖动滑条/滚轮写回 `brightnessctl set <pct>%` 并回读；无背光/mock 拒绝时保留原因且不崩溃。
- [x] SD3 **UPower / logind**：独立面板显示 mock 电量、充放电状态、功率/时长；改动 mock 状态后轮询回读更新；合盖开关启动/回收抑制子进程；无 upower 时只读 sysfs 回退。
- [x] SD4 **NetworkManager**：显示有线/无线链路与 Top 12 Wi-Fi 列表；`wifi-toggle`/`wifi-scan`/`wifi-connect`/`wifi-disconnect` 经 mock 回读；权限拒绝/服务不可用时 `connecting`/`scanning` 清空并保留原因。
- [x] SD5 **BlueZ**：显示适配器状态、扫描态、已配对/已连接设备与电量；`bt-toggle`/`bt-scan`/`bt-device` 经 mock 回读且 `busy` 正确清除；无适配器/服务不可用时清晰降级并保留原因。
- [x] SD6 **门禁**：隔离实拍证据落盘；`scripts/check-shell.sh --all` 退出码 0、`scripts/check-theme-tokens.sh` 退出码 0、`scripts/native-inventory.py` 与基线清单一致；Conventional Commit。

## 验收记录

- 实拍与日志：[docs/native-launcher/standalone-devices/README.md](../docs/native-launcher/standalone-devices/README.md)。隔离 Niri/Xvfb 1280×800、私有 D-Bus/PipeWire，`PATH` 指向 `$XDG_RUNTIME_DIR/mock-bin` 假桩；`AFLOAT_STATE_DIR` 为种子配置桶。宿主只读 sysfs 亮度在运行前后均为 `20316`，未触碰真实亮度、网络、蓝牙、电源策略、`~/.config/afloat/*` 或日用入口。
- SD1：独立 `--shell` 日志出现 `event=devices_state brightness=1 battery=1 network=1 bluetooth=1`；新版托管 `--managed-shell` 日志仅有 `[native] bar devices subscribed 1` 且无 `devices_state`/`devices_unavailable`，8 页设置中心实拍正常，`managed-checks.txt` 6/6 通过；旧版 `1a72bba6` 仍为 3 页设置、`notifications.dnd=true` 写回且 `old-gate.txt` 退出码 0。
- SD2：滑条 53%→80% 写入 `brightnessctl set 80%` 并回读 `brightness_current=52428`；滚轮 80%→90% 按 `controls.brightnessStep=0.10` 步进；mock 拒绝时只读回退 `amdgpu_bl1 31%` 并在卡片显示 `Permission denied`，宿主 sysfs 未变。
- SD3：充放电、功率与时长经 `upower -d` 的桩回读（42% 充电中 15.2 W、1h 5m；73% 放电 8.4 W、3h 20m）；合盖开关启动/回收 `systemd-inhibit --what=handle-lid-switch --mode=block --why=Afloat: standalone lid switch sleep infinity`，失败/退出均清理启用态并显示 `logind 服务不可用`；UPower 失败时轮询并回退 sysfs 只读。
- SD4：Wi-Fi 开关、扫描（`…` 忙碌态）、连接/断开、拒绝（`无权限管理网络` 且保持 LabNet）与服务不可用（`NetworkManager 服务不可用`）均实拍；列表上限 12 项，13 项候选中最低 `Overflow-13` 被剔除。
- SD5：连接/断开、忙碌态（`处理中`）、扫描窗（`bluetoothctl --timeout 8 scan on` + `…` 清理）、扫描/连接/开关拒绝（`无权限管理蓝牙`）、关闭/开启适配器（`bt_powered` 回写 yes/no）；无适配器显示 `未检测到蓝牙适配器`，服务不可用显示 `蓝牙服务不可用`。
- SD6：`scripts/check-shell.sh --all` 在隔离托管会话存活时输出 `no QML errors, no service failures`（[gate.txt](../docs/native-launcher/standalone-devices/gate.txt)）；`scripts/check-theme-tokens.sh` 退出码 0；`python3 scripts/native-inventory.py | cmp - .specs/native-migration-inventory.md` 一致；旧版回归 [old-gate.txt](../docs/native-launcher/standalone-devices/old-gate.txt) 退出码 0；提交见 `feat(native)` 与 `docs(native)`。

## 非目标

- 不实现独立模式设置中心写回、不切换 `settings.json` 写入者。
- 不由独立后端接管锁屏、壁纸、启动器或托盘所有权。
- 不改变托管模式 `bar-devices:1` 的字段、节流或视觉（`reason` 字段仅在存在时改变降级/错误文案）。
