# M5 · 托管时钟、日历日程、世界时钟与天气弹层（`bar-calendar:1`）

对应 `.specs/native-migration.md` AC-12 与 `modules/bar/widgets/ClockPopupContent.qml` / `services/CalendarService.qml` / `services/WeatherService.qml`，将原生时钟弹层从静态月历升级为完整时钟/日历/日程/世界时钟/天气弹层；不读取真实订阅地址，不修改日用启动入口。

## 协议与边界

- **能力协商**：托管顶栏 `mounted` 后发送 `bar-calendar:1`。旧版 `1a72bba6` 不订阅，零报错。
- **低频只读快照**：`NativeBridge.qml` 仅在 `CalendarService`（`eventsRevision` / `clocksRevision` / `ticktickRevision`）或 `WeatherService`（`available` / `temperature` / `condition` / `location` / `isStale`）变化时发送 `bar-calendar:<JSON>`（事件上限 120 条，仅含 `id`、`date`、`title`、`time`、`done`，不含订阅链接或敏感令牌）。
- **本地逐秒计时**：弹层展开期间，本地时钟（`HH:mm:ss` + `UTC±N` + 完整日期与星期）与世界时钟（通过 GLib `g_time_zone_new_identifier` 实时换算）在 C++ 侧逐秒刷新；弹层收起后零定时刷新。
- **交互回流**：
  - 点击月历日期原地切换选中日，并即时过滤展示该日日程；有日程的日期在网格底部显示强调色圆点。
  - 点击日程行发送 `calendar-toggle:<encodedId>` 交由 `CalendarService.toggleEventDone()` 落盘并回读刷新。
  - 点击天气刷新发送 `weather-refresh`；点击底部「打开日历侧栏」发送 `sidebar:calendar`。

## 验收条件

- [x] C1 **能力协商与实时时钟卡片**：新子进程订阅 `bar-calendar:1` 并收到 `ack`；打开时钟弹层展示 `HH:mm:ss`、`UTC±N`、日期星期与天气信息卡片，旧版 `1a72bba6` 不订阅且零报错。
- [x] C2 **月历日程圆点、选日筛选与完成切换**：隔离环境中写入私有 `calendar-events.json` 与 `world-clocks.json` 与天气缓存 → 实拍月历展示日程圆点、世界时钟行与选中日日程列表 → 点击日程切换完成态并回写落盘、点击他日切换列表。
- [x] C3 **整洁门禁**：全程 `scripts/check-shell.sh --all` 退出码 0，未读取真实 `~/.config/afloat` 或真实订阅链接。
