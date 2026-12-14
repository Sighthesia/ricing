# 启动器：独立记账、快捷键和原生确认

`feat/native-release`，发行源码 `9f6fe263`，基于 [Noctalia v5.7.0](https://github.com/noctalia-dev/noctalia/tree/v5.7.0) 的 UI 库。没有修改登录配置或日用程序。**独立启动器不等于独立桌面**。没有可信会话主机时，不展示依赖它的会话命令。

## 独立历史与托管记账

- 无 Quick 时，索引线程从注册入口对应的 Quickshell 缓存读 `launch-counts.json`，与 `$XDG_STATE_HOME/afloat/native/launch-history.json` 的增量相加。显式设置 `AFLOAT_STATE_DIR` 时直接用该目录。时间取两边较新值。启动成功以 GIO 接受请求为准，不推断目标窗口已出现。热路径只更新内存，写入由索引线程串行完成，正常退出时排空队列。适用于单实例，不支持多进程共享写同一增量文件。
- 托管时反过来：只使用主机的排名快照，只向主机发一次启动事件。私有配置中打开唯一的 Quartz Paint，出现 marker-d，Quick 从 6 变 7，未产生独立计数。**切回 Quick 不会导入独立版增量**，再次独立运行时重新叠加。
- 实拍：同名应用 Alpha 和 Beta 原先各 3 次，Alpha 更近。启动 Beta 后退出并重启，Beta 排第一，原生文件只保存 1 次，权限 0600。Quick 文件散列不变。损坏原生文件后仍可读 Quick 排名，没有用空文件覆盖损坏数据。反向损坏 Quick 文件时，仍按原生数据排序，增量从 1 到 2，保留未知字段。数据层由 agy ACP Gemini 4 Neon 实现，集成和实拍在发行分支完成。

![左上启动前、右上重启后、左下原生数据损坏、右下 Quick 数据损坏](ranks.png)

## 快捷键行为变更

**Enter 或点击执行，Ctrl+Enter 只复制组合键**。执行对象来自已加载的 Niri 绑定，保留参数边界，不把查询或格式化文案当命令。并非所有 KDL 动作都能通过 Niri 的命令行表达；失败时保留面板和选择，不自动重试。实际绑定可能有副作用。

在私有 Niri 中，临时 Mod+X 绑定只调用 touch。Ctrl+Enter 后 wl-paste 读到 Mod+X，另一次 Enter 生成一个名为「hello two words」的标记。无效动作留在启动器并显示失败。

![正常与失败提示](keys.png)

## 确认界面

新版主机和子进程协商成功后，注销、重启、关机的确认在原生启动器自身的 layer surface 上完成。旧目录协议仍可交还原有 Quick 界面。锁屏、睡眠不走这条新确认路径。主机重新查命令目录，延迟 250 ms 才允许回答，每次授权只消费一次。取消时恢复原编辑器，不销毁面板。执行仍归 SessionService，未迁移登录、锁屏或系统电源控制。

以下是私有 Niri/Xvfb 1280×800、1×、深色实拍。**只在临时副本里把 SessionService 的执行函数和动作进程换成无副作用的替身**。第一轮按住 Enter 约两秒，输入 abc、Esc：没有发出确认，查询仍为 logout、系统分类和高亮保留。第二轮点击：替身拒绝，显示失败；重新授权后按 Enter，替身回报完成。到最后启动临时应用前没有 unmap。真实主机另行加载并验证应用启动与日志，不对真实服务提交会话操作。

![按行：选择与波浪、确认与取消、模拟拒绝与模拟成功返回](cover.png)

左为 Quick，中为 Native 初稿，右为发行版，原尺寸同区域。Noctalia 的 ImageSourceOptions.targetSize 默认为 0，此时 decodeTargetSize 直接返回 0，设置控件宽高不会提高 SVG 的栅格尺寸。给出非零尺寸后，按实际布局和渲染倍率解码。图标清晰度已恢复；字重、字体栅格和边缘抗锯齿仍有小差别。

![Quick、初稿、现版](glyph.png)

## 性能

> 后续核查发现，本表 Native 统计卡片中心，Quick 统计标题刚露出。最后两列保留作各端历史记录，不能直接解释成同一视觉时刻。请以[统一标题口径复测](../cold/README.md)为准。

[同机原始采样](gpu.txt)。在独立工作树用 `AFLOAT_NATIVE=/发行目录/afloat-native python3 scripts/native-lab/compare.py --rounds 1`，私有 KWin/Xwayland/Niri，AMD Radeon，双方同一份 120 项目录，独立进程、默认动效。采样版本 6b58ac5c，之后仅调整确认页遮罩曲线和禁用透明度。每种条件各一次，顺序交叉；**不是统计区间，也没模拟长时间换出**。表中均为外部发送到应用报告的事件（毫秒，已加 send→ipc），不含显示器延迟。就绪后等待发生在首次打开之前。

|等待 / 打开|反馈 Quick / Native|焦点 Quick / Native|首行 Quick / Native|九行 Quick / Native|
|---|---:|---:|---:|---:|
|0 秒 / 首次|516 / 86|574 / 87|690 / 380|938 / 556|
|0 秒 / 复开|96 / 20|155 / 23|222 / 158|539 / 525|
|5 秒 / 首次|158 / 83|182 / 84|249 / 313|549 / 538|
|5 秒 / 复开|46 / 21|64 / 21|148 / 170|464 / 538|

关闭后 PSS：Quick 199.8 / 180.6 MiB，Native 73.5 / 74.1 MiB。Native 复开最大交换间隔约 17 ms，但首次还有 241 / 180 ms 的长间隔。反馈与焦点领先不表示首屏始终更快。下一步应分离首次字体和图标开销、列表实际可见时间与设计要求的错峰时长，而不是直接删动画。


## 交付和证据

[隔离实拍日志摘录](session.txt)。发行目录 launcher-9f6fe263 的 81 项清单通过 sha256sum -c，两份 ELF 直接依赖未列 Qt 或 GTK。包只包含原生程序及资源，原生确认需要此版本配套的 shell.qml、NativeBridge 和 LauncherService，不能只换二进制。旧主机无对应能力时仍走 Quick 确认。未在日用桌面部署。

- afloat-native SHA-256：`40314556a7efb0c699958dabdbf81211c61201887f1888eae61dc6a9b0f677ac`
- SHA256SUMS SHA-256：`0976671b18f1f22f3e52eb5850ccba2976fa74b7210e490eedabb18660012e03`
