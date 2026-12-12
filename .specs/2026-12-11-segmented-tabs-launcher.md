# 统一 SegmentedTabBar 组件：hover 菜单 + 启动器分类条

## 目标

把音频/网络/蓝牙 hover 菜单的三处内联分段页签抽成共享组件
`SegmentedTabBar`（`modules/lazerbar/`，注册 qmldir），四处复用
（含启动器分类条）。启动器分类条由变宽芯片改为真 segmented tab：
等宽页签（溢出时最小宽度横滚）+ 单条滑动指示条 + 图标。

## 组件契约

- `model`: `[{key, label(已解析文本), count, icon(url 或 "")}]`
- `selectedKey` / `activated(key)`；`tabObjectNamePrefix` 保持各宿主旧对象名
  （`volumeTab_` / `networkTab_` / `btTab_`）。
- 视觉：30px 页签条、底部 hairline、选中标签 DemiBold 主色、计数（mono，
  选中 accent）、14px 图标（选中/悬停 accent、其余 muted，与侧栏区块头同规格）、
  滑动指示条（`fast/OutQuint`，reducedMotion 关闭）、共享 `ClickFlash`。
- 启动器模式开关：`dimEmptyTabs`（空页签变暗且不可激活、选中除外）、
  `keyboardBrowsing`（Tab 焦点 + 左右循环跳过空页签 + ensureVisible 横滚）、
  `pressScaleOnPress`；`leftInset` 对应旧 `railPadding`。
- 图标在 lazerbar 层用 Image+MultiEffect 着色（与 `SidebarCollapsibleSection`
  同实现），不跨层引用 bar 的 BarIcon。

## 硬性约束

- 不改各宿主的切页机制（`switchTab/btTabX/tabClipHeight` 等原样保留），
  只替换页签条本体；宿主引用的 `tabBar.height/y/objectName` 保持可用。
- `LauncherCategoryBar` 对外 API 不变（chips/selected/railPadding/chipSelected/
  focusSibling/activate/indexOfChip/chipAt/ensureVisible），内部改为委托组件；
  `LauncherPage` 不改。
- 启动器类别图标走 `LauncherCategories` 分类表新增 `icon` 字段
  （lazerbar/icons 下现有资产；无合适资产的类别 icon 为空、槽位收起）。
- `OverlayPageBand` 的页面条不在本次范围。`LauncherCategoryChip` 迁后无引用，连同 qmldir 注册一并删除。
- 时长/缓动只用 MotionTokens；位移（指示条横滑、横滚）须 reducedMotion 门控。

## 验收清单

- AC-01 组件：`SegmentedTabBar` 注册完成，四处宿主引用编译通过，`check-shell.sh` 无 QML 错误。
- AC-02 Hover 三处：视觉与行为与迁移前一致（计数、指示条滑动、点击闪烁落点表面、网络页签随 hasWired 折叠、蓝牙页签随抽屉淡入），对象名不变。
- AC-03 启动器：分类条为等宽 segmented（溢出最小宽度横滚）、单滑动指示条、图标+计数；空类别变暗不可选（选中项除外）；键盘左右循环跳过空项、焦点滚动可见、回车/空格激活、激活后焦点回搜索框（LauncherPage 既有逻辑）。
- AC-04 图标数据：应用 9 类+全部、剪贴板 6 类在分类表中有 icon 字段，`chipsFor` 透传；资产缺失类别槽位收起不破版。
- AC-05 门禁：`check-motion.py` 无新增偏差，`check-theme-tokens.sh` 通过（如存在）。

## 验证记录（2026-12-11）

- AC-01/02/03/04：四处宿主迁移后 `check-shell.sh` 无 QML 错误（含删除
  `LauncherCategoryChip` 后复核）；对象名 `volumeTabBar/volumeTab_<key>`、
  `networkTabBar/networkTab_<key>`、`btTabBar/btTab_<key>` 由组件前缀保留；
  `LauncherCategoryBar` 对外 API 与 `LauncherPage` 零改动。
- AC-05：`check-motion.py` 仍为既有 9 处偏差（HEAD 对照相同，非新增）；
  `check-theme-tokens.sh` 通过。实机键盘/悬停手感未验证，需打开启动器
  方向键走一遍分类条 + 三个 hover 菜单点页签确认。
- 切快捷键模式页签抖动（2026-12-11 诊断，探针逐帧采样确认）：shortcuts
  无静态分类表，页签集由 binds 池 summary 决定，切换时经历残留旧页签→
  首批→完成三段发布，等宽均分使每次数量变化都整条瞬间重排（指示条长
  跳变 60px/帧）。修复：①会话层 shortcuts 只在（tabWidth 过渡
  `slow/OutCubic` 平滑重排；发布收敛为单步+冻结+指示条幕后落定后，
  单段 morph 无摆动，故保留）；②
  流完成时发布 summary，弱化为一段重排；③LauncherPage 加载中保留
  页签条高度。恒定 pitch 方案实测导致长标签类别溢出挤压，已撤回。
  ④深索引选中时重置到「全部」的长拖尾（先拉长再收尾）：加载期间
  `indicatorHeld` 隐藏指示条，模型在隐藏期间变化过时保持隐藏到拖尾
  落定（探针快慢两种加载时序均验证：幕后落定、发布时单段滑动呈现）。
  ⑤残留 summary 渲染（截图实证）：模式切换瞬间旧模式 summary 经新
  模式空分类表渲染成英文标签+旧计数（chipsFor 纯逻辑复现与截图一致）。
  `onModeChanged` 同步清空 summary 并清 `summaryMode` 标记，完成时
  一次到位；加载期间（判据为 summaryMode 未发布快捷键目标，与流式
  loading 标志解耦）页签条冻结上一模式页签集与选中态且禁输入。
  冻结在 `categoryChips` 绑定内声明式完成（同一次求值内缓存
  live 模型+选中态）：初版处理器捕获与绑定刷新竞态、把重置后的
  单「全部」缓存为冻结值（截图实证：加载中只剩无计数「全部」、
  完成后仍停在该帧），声明式后消除。另：页面拿到的是
  `LauncherService` 门面（`session: Services.LauncherService`），
  `summaryMode` 未转发时判据恒真、冻结永不解除——已在服务层补
  别名转发（真实服务探针复测：clipboard→shortcuts 后正确变为
  `"shortcuts"` 且计数 114）。
- 切模式列表先原样出现再消失再入场（探针逐回合采样实证）：会话在
  首批到达回合同回合提交新池，页面持握编排滞后一回合
  （`rowsCommitTimer`），复用 delegate 在间隙以 settled 状态
  （opacity 1、未持握）画出一帧，随后被持握消失、再级联入场。
  修复：会话暴露 `poolMode` 并经门面转发；页面声明式绘制门——
  池属旧模式（mismatch，覆盖 open 与首批之间的间隙）或跨模式
  换集未提交（swapPending）时列表不绘制，提交持握新行时同步
  推进已提交模式，级联首帧即首绘；同模式折叠/轮询/追加不受
  影响。真实服务+页面探针复测：切换回合 `viewVis=false`
  （swapPending=true），提交回合行已持握且列表可见，全程无
  settled 闪帧。页面晚于池挂载时无池变化推进记账（首次打开
  Loader 才建页、primeApps 已先行落地），挂载/会话绑定时以
  现有池播种已提交 id/模式对（仅记账不跑编排），否则第一次
  打开永久空白（探针复现卡死→修复后挂载即可见、切模式间隙
  仍挡绘）。
- 分类 tab 标签中心突跳（探针实证）：计数发布重建全部委托，
  位数变化（750→75→计数隐藏→1000）使居中组宽变化，标签中心
  每帧跳 3~14px。修复：模型变更时按 key 捕获已绘制中心，新
  委托以偏移起点 snap 后 `fast/OutQuint` 滑入（reducedMotion
  关闭），快速连发按绘制中心交接不断续；探针逐时采样：起点=
  旧中心、+50ms 中途值、+120ms 落定。hover 三宿主共用同一
  组件，tab 数变化时的 morph 同理受益。
- 计数数字滚动（加载环占位方案已撤回，revert 后改此案）：发布
  重建委托时按 key 捕获已显示数字，新委托自捕获值以
  `slow/OutCubic` 滚到目标值（reducedMotion 直接落定）；页签
  集变化（换模式）整组自 0 起滚，同集重算（打字过滤、流完成）
  从当前值续滚不重启。探针验证：首次 0→750、重算 750→75
  同步样本仍为旧值且中途续滚、换集同步 displayed=0 后落定。
- 切换页卡顿性能分析（探针，AFLOAT_PERF_TRACE + 同步回合/逐回合采样）：
  会话逻辑本身 ≤2ms（无页面时全程）；卡顿来自页面绑定级联——一次
  模式切换有首批提交与完成提交两轮池换绑，每轮 `_applyBatch` 在
  页面侧放大到 8~37ms（96 行结果重绑定、tab 发布重建、选择/预览
  绑定），其后帧再付 96 行 polish/paint（离屏帧间隔 44~63ms；
  实机 GPU 下帧间隔会小些，但 JS+polish 量相同）。slotSync 切换时
  0ms、缩略图队列 paced 延期、tab 委托稳态重建 ~0-1ms，均非瓶颈；
  数字滚动/中心 glide/tabWidth glide 多路动画在入场窗叠加布局，
  次要。本轮先修：①`publishCategorySummary` 只对本模式池发布
  （切模式回合不再旧池重算+整表 tab 重建，summaryMode 不再提前
  盖章，探针：切换同步样本 summaryMode="" 总数 0）；②选择几何
  同步延期到行提交回合经 pending 合并（导航探针：单步与连按 30
  次的选中框、深层滚动均跟随）。两项同步回合耗时基本持平（大头
  为行重绑定/polish 本身）。结构性优化 A 已实施（用户选）：非 stale
  刷新整流收集、完成时单次提交（`_holdForComplete`，加载态覆盖等待）；
  同模式池刷新扩为 stale 收集保持旧行可见（含应用重扫），完成时按
  当前查询文本过滤（收集期打字不回退）。探针验证：每切换仅一条
  `batch.commit.complete`（clipboard 37ms/750 条、shortcuts 16ms/138
  条），切换同步回合 45→26ms、20→15ms，落定后打字过滤正常（138→42）。
  代价：模式切换首显延迟至流完成（探针含离屏开销，剪贴板 ~270ms、
  快捷键 ~180ms）。B（窗口 96→可见+buffer）仍待定。
- 加载环冻结（冷探针实证）：环动画为纯变换，但与重活同主线程——
  预热切片冷态单片 10~51ms（首行创建/着色器/同步图标解码，及
  contentHeightChanged 每片同步选择框的 O(n) 几何读），第一次打开
  时切片与流式提交叠加，环期帧间隔 15~49ms。修复：①加载态/入场
  窗内暂停切片（已有 ≥24 行后，低于下限仍切以保首显）；②高度
  变化不再同步选择框（行提交回合统一合并）。复测：加载窗切片
  ms=0 暂停、环期 JS 回合 ≤22ms（余为适配器分块映射与完成提交
  本身），切片常态回预算 4~9ms、冷态首片尖峰留在预热期。打开即
  建页（未及预热）时序另测：加载期切片曾达 65ms 冻环、行数不足
  时入场期继续饿死级联——现加载期无条件暂停切片，提交回合
  `_ensureSlotFloor` 一次性补齐 24 行再跑持握级联，selection=0 时
  `positionToSelection` 跳过无谓的 row.y polish；暂停判据收窄为
  `rowsAnimatingIn`（settle 尾巴不再饿死物化）。复测：环窗仅余
  适配器分块回合（≤17ms），提交后首行立即级联，行数 24→96 于
  ~500ms 内补齐、busy ~1s 落定。残留：打开即建页的 ctor+首轮绑定
  同步回合 ~190ms（预热安静期后打开不付）。环窗再收窄（用户定调：
  延迟次于流畅）：分块改 32/32/48、增长因子 2、调度间隔 8→4ms，把
  加载期映射回合压到 ~14ms 单峰（热 Mod+V：open→完成 ~190ms vs
  前 ~140ms）；行/预览解码队列在 sessionLoading 时停泵（候选重算
  读几何强制 polish，且解码对象即将被换池）；打开瞬间取消在飞
  prime 流（`cancelled` 谓词逐回合查，剩余分块不再映射）。复测
  挂载打开：环窗除开场与完成提交外无 >17ms 回合，首行提交后
  立即级联。
- 加载环防闪：环延迟 200ms 才出现（短于此的加载全程不显环），
  出现后结束时播完淡出（settingsEnter）再隐藏，不再硬切；挂载/
  换会话时遇在途加载同样计时。探针：~200ms 加载全程不显环；慢
  加载环于 +200ms 显形（淡入中），数据到达后转淡出（opacity
  0.41→0.16→隐藏于 +320ms）。
- Mod+V 直达剪贴板分析（探针）：首次打开痛点=打开同步回合
  22-24ms（visible 翻转绑定级联）+ 流式分块映射回合 9-19ms×5
  （750 行分类/建 searchText）+ 完成提交 30-37ms 单回合 96 行
  级联（同前）。重开/轮询的重复劳动已消除：适配器按条目戳记
  复用已映射对象（戳记覆盖 clipboardItem 与分类器全部输入），
  无变化重流 poolMatches 放行、页面零级联；计数不变不重发布
  （tab 不重建、数字不重滚）；元数据合并自赋值不再触发整窗
  meta 重绑。复测：重开提交回合 21→3ms（集合恒等短路跳过
  sort/preferStableIcons/tally 三趟 O(750) 与同值结果赋值通知；
  分段计时 poolMs/filterMs/tallyMs/restMs 入 perf 埋点），分块
  回合 22-27ms→10-21ms（余为流启动源排序、服务 list 解析与首帧
  绘制）。首次流映射与完成提交级联为固有成本。
- 搜索栏↔页签间距：`queryGap` 8/6→4/2（随 chrome）、rail 搜索行高
  44→40（与 blocks 对齐）、分类页签行高 26→24，三段留白同步收紧。
- 底部指示条：改用共享 `TrailIndicator`（横向轴、双速拖尾 + 切换闪光，
  与工作区指示条同款），几何（长度/厚度/圆角）保持页签条主题值，
  目标中心由页签 pitch 推导；旧手写 Rectangle 已删。
