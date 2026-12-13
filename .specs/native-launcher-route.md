# Afloat 原生路线交接 · Noctalia UI

**状态：候选，尚未实施。** 接手实现的 agent 先交付可独立运行的原生应用启动器和同机对照报告。Quickshell 继续作为日常版本。是否迁移整个 Shell，等启动器实验有结果后再决定。

## 为什么值得试

目标是让用户按下快捷键后及时看到面板，内容慢时仍能输入、取消并看到加载圈。优先验证两个假设：缩小常驻工作集能否缓解长闲置后的回读延迟，以及把索引、解码移出界面线程能否减少展开中断。

- [Afloat 既有测量](shell-first-open.md) 中，独立启动器复开到首次交换回调约 12–14 ms，完整 Shell 曾出现 615 ms 的交换间隔。单独优化启动器未必能解决其他服务阻塞。
- 桌面一次约 15 分钟闲置后的展开与立即复开相比，进程主缺页约 2,992 / 235 次，最大交换回调间隔 161 / 26 ms。采样窗口按日志接收时间估算。主缺页也可能来自文件映射，系统 Swap 读入无法全部归给 Afloat。该次采样早于面板分段显示改造，须重新测量基线。
- [Noctalia 官方公告](https://noctalia.dev/blog/announcing-noctalia-v5) 报告旧版每屏约 300 MB，重写后约为六分之一。测量口径不足以预测 Afloat 收益。原生进程同样可能被换出。

## 实现边界

从包含本文件的提交创建独立分支和 worktree，记录基线 SHA。现有分段显示实现见 `43bbb891` 及其父提交。按仓库 `AGENTS.md` 工作，在独立目录构建原生二进制，保留现有入口、快捷键、插件和配置格式。禁止复制 `.git` 指针、重启宿主 Shell、修改自启动或系统换页策略。实验不接管锁屏、通知服务或会话管理。

首选 C++23、Meson、Wayland Layer Shell、EGL/OpenGL ES。先验证能否独立构建并链接 [Noctalia v5.7.0 的 lib/](https://github.com/noctalia-dev/noctalia/tree/v5.7.0/lib)，记录解析出的提交、依赖和补丁。阅读 [架构](https://github.com/noctalia-dev/noctalia/blob/v5.7.0/ARCHITECTURE.md)、[构建说明](https://github.com/noctalia-dev/noctalia/blob/v5.7.0/BUILDING.md) 和 [许可证](https://github.com/noctalia-dev/noctalia/blob/v5.7.0/LICENSE)。保留 MIT 声明并另核第三方代码、字体和资源许可。`noctalia-ui` 是上游自用静态库，未确认稳定的第三方 API。通过薄适配层隔离版本变化，核对宿主需提供的资源路径、解码器、输入与剪贴板接口。不要假定 `src/` 中的系统服务随库提供。

## 第一个交付物

| 工作 | Afloat 对照入口 | 验收重点 |
|---|---|---|
| 表面与动效 | `modules/bar/TopBar.qml`、`modules/lazerbar/{WaveSurfaceHost,FullscreenWave,MotionTokens,LazerTheme}.qml` | 固定外窗，85% 宽视口，四层波浪、主体曲线、减弱动效和顶栏预留一致。关闭后不占输入区域和键盘焦点。 |
| 先框架后内容 | `modules/lazerbar/{LauncherSurface,LauncherPage,LazerLoadingRing}.qml` | 搜索框先可用。正常路径不闪圈，慢路径在结果区显示加载圈。加载中可搜索、关闭、快速重开，旧结果不能覆盖新查询。 |
| 实际应用列表 | `services/LauncherService.qml`、`services/launcher/{LauncherSession.qml,LauncherAdapters.js}` | 真实桌面应用、排序、分类、键盘选择、长列表滚动、图标回退与激活。复用上游虚拟列表和异步纹理能力，限制缓存及每帧提交量。仅在私有会话激活无副作用的样例应用。 |
| 输入与通信 | `scripts/afloat-ipc`、`services/WindowHintTriggerService.qml` | 独立 IPC 端点，验证 Super+Space 与窗口提示竞争、Fcitx5 预编辑、候选定位、Esc、焦点归还。单独的 IPC 调用覆盖不到物理组合键。 |

首轮聚焦应用模式。剪贴板历史、快捷键页和电源操作未对齐前，不宣称完整启动器功能等价。记录真实移植成本，尤其是 QML 组件、JS 状态机、字体排版与调试热更新。

## 给实现 agent 的验收清单

以下项目由接手者按实际证据勾选。运行前读 `.agents/skills/isolated-niri-verify/SKILL.md`、`lazer-ui-style` 和 `lazer-motion-perf`。使用仓库 `scripts/isolated-session.sh` 的私有 D-Bus 环境，参考 `scripts/isolated-niri-run.sh` 隔离 HOME、XDG、Niri 和 Xvfb。现有运行器直接启动 qs，原生程序需单独的隔离启动入口。只做运行采样、截图和日志核验，遵守仓库的自动化测试限制。

- [ ] AC-01 提交可重现的依赖清单、构建与私有运行命令、原生启动器和退出清理步骤。验证原生入口独立运行，退出后原版配置不变。
- [ ] AC-02 提供连续画面与日志，覆盖首开、加载中输入与取消、快速复开、深层结果、滚动、焦点及加载失败。分数缩放、多屏和真实输入法无法覆盖的场景单列，宿主验证须另获授权。
- [ ] AC-03 同机交替运行等价的独立 QML 启动器与原生启动器，统一数据、字体、尺寸、缩放、缓存、动效和负载。完整 Afloat 另列为系统参照。覆盖进程冷启动、预热首开、立即复开、闲置 15 分钟复开，记录内存压力。不得主动给日常桌面制造内存压力。
- [ ] AC-04 分开记录请求发出、收到 IPC、首个可见反馈、可输入、首个真实应用、首屏就绪及最大帧间隔。记录进程树 PSS、SwapPss、主缺页、空闲 CPU 和渲染后端。交换回调仅作为呈现代理。附原始数据、样本数和运行条件，样本少时逐次列值，不推断 P95。
- [ ] AC-05 提交继续、调整或停止的建议。若视觉和输入达标，长闲置反馈与工作集可重复改善，且复开无明显退化，建议继续验证顶栏与后台服务。若主要收益来自虚拟列表或后台解码，优先评估把这些改进带回现有 QML + C++ 版本。若收益不稳定或输入兼容性不达标，保留原版并列出阻塞证据。

后续完整迁移涉及托盘、音频、通知、设置、剪贴板及多屏。锁屏与 PAM 需单独评审和授权，启动器实验通过不代表可以切换日常桌面。
