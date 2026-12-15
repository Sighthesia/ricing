# 托管时钟、日历日程、世界时钟与天气弹层验证记录

对应规格：`.specs/native-calendar-popup.md`（AC-12）。

## 验证环境与命令

- 隔离 Niri + 私有 D-Bus + 完全隔离的 `HOME`（写入私有 `calendar-events.json`、`world-clocks.json` 与离线 `weather-cache.json`，不触碰真实 `~/.config/afloat` 或真实订阅链接）。
- 同步以旧版 `1a72bba6` 验证向后兼容性，未修改日用启动入口。

## 验收结果

- **C1 能力协商与实时时钟卡片**：新子进程 `mounted` 后订阅 `bar-calendar:1` 并收到 `ack`；打开时钟弹层呈现 `HH:mm:ss`（实拍确认 `18:27:33` → `18:27:35` 逐秒刷新）、`UTC+8`、日期星期与本地化天气条（`21°C · 晴 · Lab City`）；弹层关闭后零定时唤醒；旧版 `1a72bba6` 不订阅且零报错。
- **C2 月历日程圆点、选日筛选与完成切换**：月历在有日程的日期（15 日、16 日）渲染强调色圆点；点击今日日程「Native Migration Sync」即时切换完成勾选并落盘至私有 `calendar-events.json`（`persisted_standup_done=True`）；点击 16 日原地切换选中态与日程列表（「Publish Release Candidate」），底部同步展示 3 个世界时钟（Tokyo / London / New York）。
- **C3 整洁门禁**：新旧两版 `scripts/check-shell.sh --all` 均退出码 `0`（`no QML errors, no service failures`）。

![托管时钟日历与天气弹层四态实拍](calendar.png)

完整时序追踪见 [`calendar.txt`](calendar.txt)。
