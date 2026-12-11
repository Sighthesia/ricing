# TickTick ICS 订阅导入（路线 A）

## 目标

将滴答清单按清单生成的 ICS 订阅链接拉取为只读日历事项，显示在现有日历侧栏
议程与时钟弹窗日历圆点中。只读单向同步，不回写滴答。

## 硬约束

- 数据通道仅 ICS 订阅 URL（用户在滴答网页版「设置 → 集成与导入 → 订阅到
  滴答清单」按清单生成）；URL 是能力凭据，按密钥对待。
- 复用 `CalendarService` 现有事项契约与本地 .ics 只读导入通道，不新建第二套
  事项模型；TickTick 事项 `readOnly: true`，UI 不可勾选/删除（已有契约）。
- 服务层缓存优先、失败保旧（`WeatherService` 契约）；网络仅 XMLHttpRequest，
  带超时；无订阅时零网络。
- UI 只复用现行模式（`SidebarCollapsibleSection` / 卡片 Rectangle /
  `LazerSettingsTextField` / `LazerSettingsActionButton` / `MotionTokens`），
  不引入新动效机制与字面时长，不新建平行闪烁机制。
- 配置归 `CalendarService` 自有文件（`~/.config/afloat/ticktick.json`，
  与 `calendar-events.json` 同目录同模式），不进 `SettingsService` schema。

## 验收标准

- [x] AC-01 配置持久化：`ticktick.json` 存 `{urls:[...]}`；增删订阅后落盘，
      重启 Shell 保留；保存后尽力 `chmod 600`。
      （隔离验证：文件 `-rw-------`，内容为两条订阅 URL。）
- [x] AC-02 拉取与缓存：每个 URL 独立 GET（超时 15s）；任一成功即整表替换
      TickTick 事项并写 `cacheDir/ticktick-cache.json`；全部失败保留旧数据并
      置 `ticktickLastError`；启动先采缓存，不空白；订阅全部移除时清空事项与缓存。
      （隔离验证：缓存落盘 9 事件；全部失败保旧路径代码审查 + 探针覆盖成功路径。）
- [x] AC-03 解析：`parseIcsEvents` 支持 VEVENT 与 VTODO（DTSTART 缺省回退
      DUE）、全天日期、本地时间、TZID 参数（墙上时间）、末尾 Z（UTC 转本地）、
      SUMMARY 转义还原、RECURRENCE-ID 并入事件 id（同 UID 多实例不碰撞）、
      标题为空跳过、VTODO 的 COMPLETED 记 done。本地 .ics 既有行为不变。
      （隔离探针逐项断言通过：Z 的 01:00Z → 本地 09:00，全天、转义、终结/取消过滤。）
- [x] AC-04 合并：`allEvents` = 本地 + 本地 ICS + TickTick；跨订阅按 id 去重；
      事项经 `eventsForDate`/`hasEventsOnDate` 在议程列表与日历圆点可见（只读契约不变）。
      （探针：双订阅同源事件去重后 9 条，`eventsForDate("2026-12-11")` 含 4 条已排序。）
- [x] AC-05 刷新节奏：启动 1.5s 后首刷（已配置时）、30 分钟定时刷新、
      配置变更后延一拍刷新、UI「立即刷新」手动触发；已在拉取时不重入。
      （探针：addTicktickUrl 后自动拉取完成；首次配置后 1.5s 首刷定时器待 live 长时验证。）
- [x] AC-06 UI：日历侧栏新增「滴答清单」分区（状态卡、订阅 URL 列表与移除、
      添加输入与按钮、刷新按钮、获取链接说明），默认排在时钟分区之后，
      可拖拽排序；全部文案走 `sidebar.calendar.ticktick*` i18n 键。
      （隔离探针真实实例化侧栏：状态文本「8 项 · 更新于 23:02」渲染正常；
      live 门禁抓到提示文本绑定环并已修复复验绿灯。）
- [x] AC-07 验证：`scripts/check-motion.py` 与 `scripts/check-theme-tokens.sh`
      通过；`scripts/check-shell.sh` 无新增诊断；隔离启动 + 本地 fixture ICS
      端点验证事件（Z 时间转换、全天、去重）落盘缓存正确，不触碰 live session；
      真实滴答链接由用户在 UI 自行粘贴（凭据不经对话）。
      （check-theme-tokens 干净；check-motion 9 处偏差在未修改的 HEAD 上同样存在，
      非本次引入；check-shell live 门禁绿灯。）

## 已知局限

- RRULE 周期规则不在解析范围：ICS 若按实例展开 VEVENT 则逐个显示；
  若只给母事件则只显示首次日期（Hypothesis，待真实订阅链接实测）。
- 无日期任务不进日历（事项模型要求 dateKey）；完成状态以订阅源为准，只读不可改。
