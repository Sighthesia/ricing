# 日历事件提醒（到点 + 全天置顶）

## 目标

Afloat 日历事件（含滴答 ICS 导入）到点提醒：定时事件经顶栏消息带弹出
一次性通知；全天事件生成 sticky 置顶通知，需用户手动关闭。

## 硬约束

- 复用现有通知栈，不新建提醒 UI：定时走 `TransientMessageService.announce`
  （本地通知通道），全天走 `NotificationService` 的 recordNotification +
  setSticky（历史条目 + sticky 区/carousel，关闭即现有卡片关闭路径）。
- 扫描归 `CalendarService`；纯分类逻辑（到时判定、全天筛选、旧键修剪）入
  `services/calendar/CalendarLogic.js`，服务只做副作用（弹出/注入/落盘）。
- 已提醒/已置顶状态跨 Shell 重载保留（`cacheDir/calendar-reminders.json`）；
  只处理当天事件，过期条目自动修剪（置顶条目同步从通知历史移除）。
- 已完成（done）事件不提醒；只读事件（ICS/滴答）与本地事件一视同仁。
- 不改 `announce` 既有调用的默认行为（key 参数可选，缺省仍为 "announce"）。

## 验收标准

- [x] AC-01 定时提醒：当天带时间、未完成、时间已到（HH:mm ≤ 当前时刻）的
      事件经 announce 弹出（标题=事项名，含逐条独立 key 不互相覆盖），
      每条仅一次，Shell 重载后不重复弹。
      （探针：ProbePast 弹出 transient 条目，二次扫描 handled 仍只有 1 条不重弹。）
- [x] AC-02 全天置顶：当天全天（time 空）未完成事件生成 sticky 通知条目
      （id 含事项 id 与日期，appName 为日历来源名），出现在通知历史 sticky
      区；用户手动关闭（removeHistory）后当日不再重新出现；次日旧条目
      自动移除。
      （探针：stickyHistory 含 ProbeAllDay 条目 sticky=true；关闭后不重现靠 pinned
      注册表仍持有该 id 实现；次日移除靠扫描时 desired 集比对实现。Live 实测补强：
      通知历史不落盘而注册表落盘，进程重启后须在采纳时以 hasNotification 校验、
      丢弃已消失的条目再由首扫重新注入；同会话内手动关闭仍靠注册表防重现。）
- [x] AC-03 触发时机：服务启动后首扫、事件表 revision 变化后延一拍扫描、
      30s 定时扫描；扫描重入安全（不并发改状态）。
      （状态未采纳完时扫描直接返回 false，探针实测该门控。Live 实测补强：
      CalendarService 是懒单例，提醒定时器须由 shell.qml 启动预热队列第 3 项
      显式构造才存在；`calendar-events.json` 需 watchChanges 才吃外部写入。）
- [x] AC-04 状态持久化：handled/pinned 注册表写 `calendar-reminders.json`
      并在启动采纳（不回放已提醒事件）；日期滚动时旧键修剪落盘。
      （纯逻辑 pruneReminderKeys 探针断言：昨日键丢弃、当日键与无日期键保留。）
- [x] AC-05 验证：隔离探针（真实服务 + 合成今天事件：已到时刻 / 未到时刻 /
      全天 / 明天 / 已完成）断言弹出与置顶条目状态，`check-shell.sh` live
      门禁无新增诊断；文案走 `calendar.*` i18n 键。
      （live 门禁仅剩 Media.qml 两条浏览器封面临时文件缺失，与本次无关。）
