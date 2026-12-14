# Native 启动器行为对照 · M2 / AC-04

- 以本仓库 Quick 的 LauncherLogic、LauncherAdapters、LauncherSession 和 NiriShortcutService 为准，不改变日用入口。保持 Noctalia 的视图、事件与动画链。仅在临时 HOME、私有 D-Bus 的隔离 Niri 拍摄，使用合成快捷键与无害标记应用；不运行锁屏、电源、真实快捷键或其他真实应用。不写/跑自动化测试。
- [x] AC-B1 主代理：对照实际查询字段、空白、频率/最近使用和同名排序；核对分类数、应用标记与查询结果。
- [x] AC-B2 主代理：托管版复用 Quick 的五项内置命令、分类、图标和确认路径。不能用任意字符串启动命令，不绕过原有确认；不把不存在后端的操作放到独立版。验证检索与可取消的确认交接，不真正执行。
- [x] AC-B3 Gemini 4 Neon 通过 agy ACP：仅改 native/sources.cpp 和 native/sources.h 的快捷键数据层，可增 native/shortcut*.h；以实际入口 NiriShortcutService、NiriShortcutParser、LauncherAdapters 为准（不套用窗口提示的 NiriActionLabel 翻译），改善快捷键解析、标签、描述、可搜字段与排序。保留 Enter 仅复制组合键，复制结果不得混入描述；沿用已有助手和取消机制，不执行 KDL 内容、不加运行时依赖，不改其他模块。主代理负责界面和实拍。
- [x] AC-B4 主代理：集成编译、同配置 Quick / Native 实拍，记录结果及边界，打包校验，不因局部通过勾选整个 AC-04。
- [x] AC-B5 实拍发现应用图标回退不一致。原生进程复用固定版 Noctalia IconResolver，不接 GTK 或 Qt 界面、不在输入线程查主题；复查图标、打包与来源。

[分项实拍、回读、发行校验和未覆盖边界](../docs/native-launcher/behavior/README.md)。
