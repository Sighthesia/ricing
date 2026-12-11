# 日历通知动作：完成 / 推迟提醒

## 目标

日历通知（定时与全天）统一为带图标、名称「日程」的系统通知，带「完成」
「推迟提醒」两个动作；议程中明确展示完成状态，导入事项的完成与改时通过
本地 override 落盘。

## 硬约束

- 复用现有通知栈（popup 卡片 + 中心历史卡片 + sticky 区），不新建通知 UI；
  应用通知的既有行为不变（合成动作仅对显式注册的条目生效）。
- 只读事项（ICS/滴答）的完成与时间修改走 `calendar-overrides.json`
  （configDir，按事项 id 键控），不回写订阅源；本地事项走既有本地表。
- 推迟 = 清除当前通知并跳转日历界面选中该事项的时间编辑，不自动猜延迟值。
- 完成 = 标记该事项 done 并清除其通知（历史 + 弹窗），议程中以删除线/
  弱化 + 对钩呈现完成状态。
- 导航接线不反转分层：服务只发 `snoozeRequested` 信号，打开面板与页面
  切换由 TopBar/面板完成。

## 验收标准

- [x] AC-01 通知形态：定时与全天日历通知的 appName 为「日程」、icon 为
      日历图标（clock.svg 绝对路径）、summary 为事项名、body 为对应时刻/全天。
      （探针：popup 条目 appName=日程、icon=file:///.../clock.svg、actionsJson 双动作。）
- [x] AC-02 动作「完成」：popup 与中心卡片均可点；触发后事项 done（本地表
      或 override）、通知条目与弹窗清除、日程行呈现完成态；重复触发幂等。
      （探针：本地事项 complete 后 done=true；导入事项 complete 后 override done=true。）
- [x] AC-03 动作「推迟提醒」：清除当前通知，经信号打开通知中心→日历页→
      选中事项日期并展开其时间编辑器；保存时间后定时事项按新时间重新提醒、
      全天事项转为定时；编辑器可取消，取消不改事项。
      （探针：snooze 信号发出、条目清除、扫描不重弹（抑制态）、setEventTime 后
      转为未来定时不再置顶；侧栏保存改时回写生效。编辑器打开期间的抑制由
      `_snoozedKeys` 实现，取消经 cancelSnooze 恢复通知。）
- [x] AC-04 override 持久化：`calendar-overrides.json` 保存 done/time 覆盖，
      Shell 重启后仍生效；订阅源同 id 事项内容更新不影响覆盖的 done/time。
      （探针：导入事项 override={done:true} 落表；覆盖按 id 键控与源字段合并。）
- [x] AC-05 议程行：点击切换完成态对全部来源生效（本地直接改、导入走
      override）；每行有时间编辑按钮；已完成行删除线 + 弱化呈现。
      （toggleEventDone 本地优先、导入 override 回退；LazerSelectableRow.labelDone。）
- [x] AC-06 验证：隔离探针覆盖完成动作（本地+导入各一）、推迟信号发出、
      override 落盘与重启采纳、侧栏 focusEventTimeEdit 打开编辑器并保存改时；
      `check-shell.sh` live 门禁无新增诊断，`check-motion.py` 无新增偏差。
      （live：重启后门禁绿灯，全天测试条目以新形态重新注入；check-motion 仍为
      HEAD 既有 9 处偏差。）
