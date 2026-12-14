# 启动器行为对照

在 1280×800、1×、深色配置的隔离 Niri 中分别启动具名 Quick 和托管 Native。两边用同一组 4 个临时应用、4 条快捷键、相同的频率和时间戳。每次独立 HOME、D-Bus 和 Wayland；画面均为真实合成帧的裁切或缩放。初次误用未导出的 `launcher open`，未出现窗口，不计入结果。以下使用 `launcher toggle`，先确认所有者。

## 应用和搜索

- 同一查询 `quartz`，临时项按启动次数 6、3、3、3 排列。后三项中最近启动的 Studio Pro 先出现，剩下两项同名、同次数、同时间，按 ID 确定 Alpha 在 Beta 前。原版 Native 在这组排序上已经正确。
- 选择 Alpha，再追加 ` studio`，它从第 3 行移至第 2 行，仍保持选中。将搜索词替换为含首尾空格及内部连续空格的 `  quartz   studio  `，原生从 0 条修正为 3 条。
- 目录差异来自 GIO 菜单可见性和 Quick 桌面条目规则。实拍中 `systemsettings` 从 1 项变成和 Quick 相同的 2 项。保留 Hidden / NoDisplay 排除，不再额外套用菜单的 OnlyShowIn 过滤。
- 不关面板新增 Aurora，结果从 4 条增至 5 条。查询临时应用并检查画面后按回车，只生成预期的 marker-e。重开并在搜索中移走该桌面文件，结果回到 4 条。此处没有启动真实应用。

同一空白查询，从左到右为 Quick、旧 Native、新 Native：

![空白折叠](whitespace.png)

![同一搜索中新装、移除临时应用](catalog.png)

## 托管命令和确认

搜索 `launcher.cmd` 展示锁屏、注销、重启、关机、睡眠。仅支持目录协议的托管子进程请求这份数据；主机用 LauncherAdapters 生成本地化标题和说明。激活只回传 ID，主机重新查表，确认策略不从子进程读取。旧主机与独立进程不冒充会话服务。

以下为保留的旧交接路径。新主机和子进程的[原生确认实拍](../ownership/README.md)不再卸载启动器。

输入 `logout` → Tab 选「系统」→ 观察唯一的「注销」结果后 Enter → 原有全屏确认页 → Esc。原生面板在确认前释放输入并退场，返回时恢复搜索词、分类和选中项。未确认注销，未执行锁屏、睡眠或其他电源操作。

![系统分类、确认页、取消返回](confirmation.png)

## 快捷键

agy ACP 的 Gemini 4 Neon 实现数据层。以启动器实际使用的 NiriShortcutService 为准，无自定义标题时用动作摘要而非窗口提示的翻译。快捷键组合与说明分开，检索范围为标题、组合键、动作详情和分类。分类来自整个池，输入查询后保留零结果的分类位置。


`>key ` 的四个结果按显示名排序为 Alpha Studio、Quartz Canvas、focus column left、spawn "alacritty"。首版把标题转小写再排序，导致 focus 排到 Quartz 前；现在只有搜索字段转小写。Apps 类为 2 项，输入 windows 只剩 1 项；Esc 保留前缀并恢复 4 项。`>KEY quartz` 能从应用页直接进入，替换整个查询后回到应用。这里拍摄的旧版按 Enter 只复制组合键。现版与 Quick 一样用 Enter 或点击执行绑定，Ctrl+Enter 单独复制组合键。

上排 Quick、下排 Native；左列内置命令，右列快捷键：

![Quick 和 Native 命令及快捷键对照](results.png)

## 图标与目录

5 秒后取首屏稳态，Quick、Native 都是 131 条（含 4 个临时应用和 5 个内置命令），分项依次为游戏 6、开发 14、图形 10、媒体 20、网络 10、办公 12、系统 22、工具 31、其他 6。早期截图中计数还在过渡，不当作目录差异。未加入临时应用的独立目录日志中，按 ID 和 Categories 排序比较的 122 条记录一致；不能据此断言其他桌面环境等价。

[Noctalia 图标解析器](../release.md) 在原来的后台索引线程读取图标主题，应用安装、移除触发新一轮枚举。下图从左到右为 Quick、接入解析器前的 Native、接入后的 Native。系统设置不再显示通用占位图。Qt 和 Noctalia 使用的主题及回退次序不同，图案不保证相同。

![系统设置图标对照](theme.png)

## 发行范围

候选版本 `7bbcfdbe`，Noctalia `e0a43741`。原生程序 SHA-256 为 `95852972d16046eef565e64dac255ddd248a58ca6a543e3a1515aaa387bb2d4c`；目录及压缩包内分别核验 81 项，两个 ELF 均无 Qt、GTK 直接依赖。新建和重复暂存的 Noctalia 文件与实际构建目录比对一致。本轮没有重复整个空目录全量编译。

内置命令需要配套的 NativeBridge、LauncherService、TopBar；**单换二进制不能给旧 Quick 主机增加命令**。独立版仍不提供这五项会话操作。未切换日常登录配置，未验证所有 KDL 语法、其他语言环境下的排序、仅更改主题的热切换和物理屏长闲置性能。Native 沿用已有助手遍历配置及 include，而 Quick 的启动器入口读 binds.kdl，其他配置可能显示更多条目。

最终发行目录直接启动后，验证了 `>clip ` 入口、双栏、选区复制、图片筛选、切回应用和回退 Quick。私有剪贴板读回 `Desk / 001 — Nati`，PNG 原始字节和复制结果 SHA-256 相同。隔离日志检查均未报告 QML 错误或服务失败，隔离环境告警不计入。

[实拍和日志摘录、目录摘要及发行清单](evidence.tar.gz) · [本轮验收范围](../../../.specs/native-launcher-behavior.md)。截图去掉了与启动器无关的顶栏；目录摘要取去尾分号的 `ID|Categories`，按行升序、UTF-8、换行分隔，无结尾换行。
