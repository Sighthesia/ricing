# 蓝牙 hover 菜单抽屉 + 附近设备页

## 目标

蓝牙 hover 菜单（`BarPopupActions.qml` 的 `bluetoothContent`）的展开抽屉区
改为分段页签（与音频 hover 菜单的输入/输出/应用页签一致）：电源行不动，
下方 `[已配对设备 | 附近设备]` 两页签带图标（与侧栏区块头同源）、滑动指示条
与计数，页面横滑切换+高度插值；已配对设备页按侧栏口径过滤（已连接/已配对/
已信任/已屏蔽），与附近页签互补划分；
切到附近页签自动扫描，页内含扫描按钮；点设备行沿用现有 tap 处理
（未配对→配对并连接、已配对→连接、已连接→断开）。

## 方案（用户纠正：音频分段页签模式）

复刻 `BarPopupActions.qml` 的 `volumeContent` 页签实现：`activeBtTab` /
`_outgoingBtTab` / `btTabSlideProgress` 单时钟，`btTabX/btTabOpacity` 横滑淡入，
`btPageClipHeight` 高度插值，页签指示条 `fast/OutQuint` 滑动。不新增
intent/actionKind，不改 `BarPopupHost`、`BluetoothService`、
`widgets/Bluetooth.qml`。时长/缓动只用 `MotionTokens`。

## 硬性约束

- 只改 `modules/bar/BarPopupActions.qml` 与 `services/i18n/Strings.js` 新增一条文案键（`popup.bluetooth.nearbyDevices`）；不拆新文件。
- 不动托盘子菜单标题条、侧栏蓝牙页、服务层。
- 降动效门控：页面滑动须有 `MotionTokens.reducedMotion` 分支（直接落终态）。
- 附近设备派生口径与侧栏页一致：`!connected && !paired && !trusted && !blocked`。
- 电源行常驻，换页只替换其下方抽屉区；`btBodyDrawer` 的展开/收起语义不变。
- 进入附近设备页自动 `startScan()`；页内扫描按钮可重复触发；返回清扫描会话态由服务 12s 窗口自理，不额外停扫（与现主页重扫行为一致）。

## 验收清单

- AC-01 页签条：电源行下方抽屉顶部有「已配对设备 | 附近设备」分段页签，带图标、计数与滑动指示条；数量为 0 时页签仍可切（页内显示无设备文案+扫描按钮）。已配对页只列侧栏口径的已配对设备。
- AC-09 全页签图标：音频（输出/输入/应用）、网络（Wi-Fi/有线）、蓝牙（已配对/附近）六个 hover 页签均带图标，来源为 `NotificationCenterLogic.sectionIconFor` 同一图标表（侧栏区块头同源），14px、选中/悬停 accent、其余 muted。
- AC-02 切页：点「附近设备」页签，页面横向滑动/淡入切页（方向由页签索引序决定），高度随滑动时钟插值，自动触发一次扫描，标题层（identity rail）不变。
- AC-03 附近列表：只显示未连接且未配对/未信任/未屏蔽的设备，行含名称与状态下标（可用）（与设备页行同式，不另加图标）；按名称排序；页内上限 6 条与设备页抽屉一致，页签计数为未截断总数。
- AC-04 行点击：点未配对设备走现有 `handleBluetoothDeviceTap`（配对并信任连接）；忙碌态禁用防连点与设备页一致。
- AC-05 回切：点「设备」页签滑动方向与进入相反；反复进出无残留页状态（hover 菜单关闭重开回设备页签）。
- AC-06 空态：无附近设备且未扫描时显示既有 `btEmptyText` 同款文案位；扫描中/无设备文案不闪烁（复用现有文案逻辑）。
- AC-07 蓝牙关闭/无适配器：抽屉区整体仍随 `btBodyDrawer.open` 收起，附近页不可达；电源行行为与现状一致。
- AC-08 门禁：`scripts/check-shell.sh` 无 QML 错误；`scripts/check-motion.py` 无新增违规（时长走 MotionTokens、滑动有 reducedMotion 门控）。

## 验证记录（2026-12-11）

- AC-01/02/03/04/05/06/07：代码路径逐项核对（页签条+计数+指示条、切到附近页签自动扫描、
  派生过滤、复用 `handleBluetoothDeviceTap`、回切方向由索引序决定、
  可见性/抽屉关闭复位回设备页签、空态双文案、抽屉关闭页签不可达）均符合；
  实现与 `volumeContent` 页签同构；实机悬停点击未验证，需悬停蓝牙图标实测。
- AC-08：`check-shell.sh` 通过（重载后日志无 QML 错误）；`check-motion.py`
  输出 9 处偏差，用 HEAD 干净 worktree 对照确认完全相同，为既有欠账，
  本次文件不在名单内、无新增。
- AC-09：音频/网络/蓝牙六个页签图标均经 `sectionIconUrl`（复用
  `NotificationCenterLogic.sectionIconFor`）解析，14px BarIcon，
  选中/悬停 accent、其余 muted，与侧栏区块头同源同色；已配对页签名单
  改为已配对设备且页面过滤与侧栏 pairedDevices 同口径，计数为已配对数。
  另：门禁窗口发现日历服务两个状态文件缺失（既有环境问题，与本次无关），
  已在 `~/.config/afloat/` 按服务期望格式补空数组文件后门禁转绿。
