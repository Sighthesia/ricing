# 独立模式设备后端（M4 / AC-08、AC-09 后端部分）验收证据

规格：[native-standalone-devices.md](../../../../.specs/native-standalone-devices.md) · 托管设备弹层：[shell/devices.md](../shell/devices.md) · 发行方式：[release.md](../release.md)

在私有 Niri/Xvfb（1280×800，1×）、私有 D-Bus/PipeWire 与空配置桶内执行，不触碰真实 `~/.config/afloat`、`qs -c afloat` 或宿主机硬件。独立模式以 `afloat-native --shell` 启动；托管回归以 `afloat-session --desktop` 驱动新/旧二进制。`PATH` 前面的 `$XDG_RUNTIME_DIR/mock-bin` 为 `brightnessctl` / `upower` / `nmcli` / `bluetoothctl` / `systemd-inhibit` 假桩（调用写入 [mock-calls.log](mock-calls.log)），种子配置位于私有 `AFLOAT_STATE_DIR`。宿主只读 sysfs 背光在运行前后均为 `20316`。

## 证据索引

- [checks.txt](checks.txt)：独立模式隔离验证 39/39 项通过（亮度、UPower/logind、NetworkManager、BlueZ、宿主 sysfs 未改动）。
- [native.stderr.log](native.stderr.log)：独立 `--shell` 运行 trace，含 `event=devices_state brightness=1 battery=1 network=1 bluetooth=1`、`brightness_request ... backend=standalone` 与弹层开关事件。
- [mock-calls.log](mock-calls.log)：假桩实际收到的命令序列（采样、`brightnessctl set`、`nmcli device wifi ...`、`bluetoothctl ...`、`systemd-inhibit ...`）。
- [managed-desktop.png](managed-desktop.png) / [managed-preferences-8pages.png](managed-preferences-8pages.png)：新版二进制在托管模式下正常挂载顶栏并进入 8 页设置中心。
- [managed-checks.txt](managed-checks.txt) / [managed-shell.log](managed-shell.log)：托管模式 6/6 项通过；日志只有 `[native] mounted desktop v1 1` 与 `[native] bar devices subscribed 1`，没有 `event=devices_state` 或 `devices_unavailable`（`!config.managed` 才创建 `Devices`）。
- [gate.txt](gate.txt)：托管隔离会话存活时 `scripts/check-shell.sh --all` 输出 `no QML errors, no service failures`（退出码 0）。
- [old-desktop.png](old-desktop.png) / [old-three-pages.png](old-three-pages.png) / [old-dnd-toggled.png](old-dnd-toggled.png)：旧版 `1a72bba6` 仍为 3 页设置（外观/顶部栏/通知），通知页免打扰开关写回成功。
- [old-gate.txt](old-gate.txt) / [old-after-dnd.json](old-after-dnd.json) / [old-shell.log](old-shell.log)：旧版回归门禁退出码 0，`notifications.dnd=true` 回读。
- [sd1-00-bar-initial.png](sd1-00-bar-initial.png)：独立顶栏初始态（蓝牙 98%、亮度 53%、电池 73%）。
- SD2 亮度：[sd2-01-brightness-mock.png](sd2-01-brightness-mock.png) 初始 53%；[sd2-02-brightness-80.png](sd2-02-brightness-80.png) 滑条写至 80%；[sd2-03-brightness-wheel.png](sd2-03-brightness-wheel.png) 滚轮 +10% 至 90%；[sd2-04-brightness-denied.png](sd2-04-brightness-denied.png) 拒绝后回退 `amdgpu_bl1 31%` 并显示 `Permission denied`。
- SD3 电源：[sd3-01-battery-discharging.png](sd3-01-battery-discharging.png) 73% 放电 8.4 W、3h 20m；[sd3-02-battery-charging.png](sd3-02-battery-charging.png) 42% 充电 15.2 W、1h 5m；[sd3-03-lid-on.png](sd3-03-lid-on.png) / [sd3-04-lid-off.png](sd3-04-lid-off.png) 合盖开关开/关；[sd3-05-lid-fail.png](sd3-05-lid-fail.png) 抑制失败后复位；[sd3-06-battery-sysfs-fallback.png](sd3-06-battery-sysfs-fallback.png) UPower 失败只读回退并显示 `logind 服务不可用`。
- SD4 网络：[sd4-01-network-wifi.png](sd4-01-network-wifi.png) 有线链路与 Wi-Fi 列表；[sd4-02-network-scrolled.png](sd4-02-network-scrolled.png) 滚动后末尾 `Extra-13 5%`；[sd4-03-network-cap12.png](sd4-03-network-cap12.png) 13 项候选中 Top-12 上限（`Overflow-13` 被剔除）；[sd4-04-network-scanning.png](sd4-04-network-scanning.png) 扫描中 `…`；[sd4-05-network-scan-done.png](sd4-05-network-scan-done.png) 扫描完成；[sd4-06-network-connecting.png](sd4-06-network-connecting.png) 正在连接；[sd4-07-network-connected.png](sd4-07-network-connected.png) 连接到 CafeGuest；[sd4-08-network-disconnected.png](sd4-08-network-disconnected.png) 断开；[sd4-09-network-connect-denied.png](sd4-09-network-connect-denied.png) 连接被拒 `无权限管理网络`；[sd4-10-network-scan-denied.png](sd4-10-network-scan-denied.png) 扫描被拒原因；[sd4-11-network-wifi-off.png](sd4-11-network-wifi-off.png) / [sd4-12-network-wifi-on.png](sd4-12-network-wifi-on.png) Wi-Fi 关/开；[sd4-13-network-service-down.png](sd4-13-network-service-down.png) `NetworkManager 服务不可用`。
- SD5 蓝牙：[sd5-01-bluetooth-panel.png](sd5-01-bluetooth-panel.png) 适配器、设备与电量；[sd5-02-bluetooth-busy.png](sd5-02-bluetooth-busy.png) `处理中`；[sd5-03-bluetooth-connected.png](sd5-03-bluetooth-connected.png) 连接成功；[sd5-04-bluetooth-fail.png](sd5-04-bluetooth-fail.png) 拒绝原因 `无权限管理蓝牙`；[sd5-05-bluetooth-off.png](sd5-05-bluetooth-off.png) / [sd5-06-bluetooth-on.png](sd5-06-bluetooth-on.png) 适配器关/开；[sd5-07-bluetooth-scanning.png](sd5-07-bluetooth-scanning.png) 扫描中 `…`；[sd5-08-bluetooth-scan-done.png](sd5-08-bluetooth-scan-done.png) 扫描结束；[sd5-09-bluetooth-scan-fail.png](sd5-09-bluetooth-scan-fail.png) 扫描被拒原因；[sd5-10-bluetooth-disconnected.png](sd5-10-bluetooth-disconnected.png) 断开；[sd5-11-bluetooth-no-adapter.png](sd5-11-bluetooth-no-adapter.png) `未检测到蓝牙适配器`；[sd5-12-bluetooth-service-down.png](sd5-12-bluetooth-service-down.png) `蓝牙服务不可用`；[sd5-13-bluetooth-toggle-denied.png](sd5-13-bluetooth-toggle-denied.png) 开关拒绝并保持开启。
- [sd6-00-bar-final.png](sd6-00-bar-final.png)：最终顶栏状态（网络、蓝牙 98%、亮度 53%、电池 73%）。

## 交互与回读核对

| 域 | 操作 | 结果 |
|---|---|---|
| 亮度 | 面板点 80%、顶栏滚轮 80→90% | `brightnessctl set 80%` / `set 90%`；mock `brightness_current` 52428；`controls.brightnessStep=0.10` 决定步进 |
| 亮度拒绝 | mock `brightness_mode=deny` 后尝试写 80% | 只尝试不写入（58981 不变）；面板回退 `amdgpu_bl1 31%` + `Permission denied`；宿主 sysfs 20316 不变 |
| UPower | `upower -d` 充/放电状态切换 | 73% / 8.4 W / 3h 20m 与 42% / 15.2 W / 1h 5m 回读；失败时只读 sysfs 回退 |
| logind 合盖 | 开/关合盖开关 | 启动/回收 `systemd-inhibit --what=handle-lid-switch --mode=block --why=Afloat: standalone lid switch sleep infinity`；拒绝/服务失败清 `lid_running` 并保留原因 |
| NetworkManager | 扫描、连接 CafeGuest、断开、Wi-Fi 关/开 | mock 收到 `nmcli device wifi rescan` / `connect CafeGuest` / `device disconnect wlan0` / `radio wifi off|on`；状态回读与忙碌态清除 |
| 网络拒绝/降级 | 连接被拒、扫描被拒、NM 不可用 | 状态保持 LabNet，卡片原因 `无权限管理网络` / `NetworkManager 服务不可用` |
| BlueZ | 连接/断开、开关适配器、扫描 | `bluetoothctl connect/disconnect`、`power on|off`、`--timeout 8 scan on` 经 mock 回读；`bt_scanning` 与 `busy` 在完成/失败/超时后清除 |
| 蓝牙拒绝/降级 | 连接、扫描、开关被拒；拔掉适配器；服务失败 | 状态保持并显示对应原因；无适配器/服务失败时面板降级并禁用控制 |

## 实现备注

- `runCommand` 曾把 stdout/stderr 双管道 EOF 但子进程尚未回收的瞬时状态误判为超时（`timedOut`、退出码 124）；现继续等待 `waitpid` 回收，快速命令不再丢失回读。
- `main.cpp` 为 SIGTERM/SIGINT 设置了线程掩码，`fork()` 子进程继承后导致 `systemd-inhibit` / `bluetoothctl --timeout` 的清理处理器不执行；`runCommand` 与 `startChild` 在 `execvp` 前重置空信号掩码，子进程可正常响应终止并移除运行标记。
- 独立模式不改变 `bar-devices:1` 字段语义，不新增 `settings.json` 写入者；托管模式仍只经 `Controls::updateDevices()` 消费宿主快照。

## 已知边界

- 本证据仅在隔离单屏、简体中文、假桩环境采集；真实硬件背光、真实 Wi-Fi 扫描/连接、真实蓝牙配对/音频切换与真实物理合盖需在真机人工复核。
- 未实现独立模式设置中心写回、未切换 `settings.json` 写入者、未接管锁屏/壁纸/启动器/托盘所有权；未修改日用启动入口、`binds.kdl`、`misc.kdl`、`Afloat/Native/mode` 或 `lock-test.qml`。
