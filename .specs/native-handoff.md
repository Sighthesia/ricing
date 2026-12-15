# Native 首批入口交接

关联 [M0–M1](native-migration.md) 的 AC-01 / AC-02；签名由 [静态清单](native-migration-inventory.md#静态-ipc10-个目标41-个方法) 给出。这里记录每个目标当前的消费者、执行权和切换前提，而非承诺已存在等价的原生命令。外部调用方只能列出本机已知入口。

|目标 / 交接包|调用方|当前执行与写入权|兼容与回退|
|---|---|---|---|
|launcher · M2|Super+Space、Super+V 直连 qs，栏按钮、启动器动作|LauncherService；托管且经典页关闭时转交 Native。排名、rail 仍由 Quick 写|保留 toggle/openClipboard/openShortcuts；classic 供迁移期使用，chrome、iconStats 留原诊断。不能用重发 toggle 做失败重试|
|island · M2/M3|生成的热键片段走 sh + afloat-ipc|配置了 Native 时 ipcOwner 是 LauncherService；未配置时由 IslandService 持有|open/close 为显式动作，不转换成 toggle。保留独立的纯 Quick 语义|
|native · M7|操作员、会话入口|NativeBridge 控制启停和实际状态；preferences 试用托管设置，不支持时由 Quick 打开；stop 不删除本地选择器|托管版 stop/start 只影响本次会话；独立版不得照搬 stop 语义|
|settings · M6|设置快捷键、面板与诊断|SettingsService、BarLayoutService 分别写 settings.json、layout.json|toggle 与 7 个诊断方法都留在 Quick；模拟 hover、mask 调试并非普通只读查询|
|debugFullscreenBar · M3|开发诊断|shell.qml 的 state 输出日志，无配置写入|过渡保留；独立期用逐屏状态替代|
|BrightnessService · M4|亮度键、设置|BrightnessService 发动作，系统设备回读|setBrightness 的参数是相对增量，不是绝对值；step 使用用户步长|
|VolumeService · M4|音量键、麦克风键、设置|VolumeService → PipeWire 默认设备|setSinkVolume 虽名为 set，IPC 收的是有符号增量且目标上限为 1。对照静音解除与输入/输出设备，不能直接转发给实验混音器|
|LidService · M4|合盖策略、设置|LidService 持有策略，系统回读|bool 写入与只读查询分开；无设备或权限不当作写入成功|
|MediaService · M5|播放热键、媒体面板|MediaService 选择播放器，MPRIS 持有播放状态|playPause、previous、next 均不重试；debugState 需保留字符串返回|
|lock · M8|锁屏入口、会话|Lock 与认证上下文持有唯一生命周期|isLocked 只读；unlock 不是免认证放行。未放行前整组留给 Quick，不做自动锁定演练|

## 放行顺序

1. 日常宿主仍是具名 Quick。即使 Native 子进程存在，也不能绕过父进程对经典页、焦点、显示器和锁屏的判断。无明确路由时保持原脚本，不自动猜测。
2. 在独立的私有运行目录核对快照与签名。无服务、协议不匹配、能力缺失、回执超时必须可区分。超时并不证明动作未执行，不能自动双发。
3. 登录入口与热键生成器最后切换。既要保留直接执行脚本的入口，也要兼容由 sh 解释的入口。不切换主机 Niri 配置来验证私有版本。

基线取自 74dc3d47 的服务声明、具名实例 qs ipc -c afloat show 和本机 Niri 的 binds.kdl、afloat-hotkeys.kdl、misc.kdl。运行证据与构建版本见 [M0 发行记录](../docs/native-launcher/release.md)。
