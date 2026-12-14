# Native 剪贴板 · 独立预览

M2 / AC-04 的预览路径。UI 以 LauncherPage.qml 的 previewPane 为准，真实的列表、hover、键盘和服务回读贯通。禁用宿主剪贴板、真实会话、自动化测试。合成内容只在私有 Niri 内写入。应用、快捷键和托管回退不变。

## 边界

- 主代理负责 native/panel.cpp、原生视图、构建、私有 Niri 实拍和最终验收；Neon 只负责 native/sources.h、native/sources.cpp 的异步数据层。沿用 Sources::Worker、eventfd、GIO 和 Noctalia decodeRasterImage；不引入新常驻进程。
- Sources 公开成员：`struct Preview { std::string id, text, error; std::vector<std::uint8_t> rgba; int width = 0, height = 0; bool loading = false; } preview;`，以及 `void requestPreview(std::string id);`、`void copyText(std::string text);`。空 ID 取消并清理。同 ID 已完成或在途不重复请求；失败可显式重试。RGBA8 直 alpha。状态只在主线程发布。
- 行元数据沿用 Row，不追加字段；title 仍为 cliphist 摘要，subtitle 仍为“文本”或“二进制数据”，最终类型由预览解码确认。发布预览通知现有 fd，**不得**推进 Sources::revision（仅列表/动作使用），避免重建行和重置选择。失败只写 preview.error，不污染列表。复制选区用现有文字复制路径，保留原整条复制与删除。
- 只为当前 Clipboard 行中的有效数字 ID 执行 cliphist decode，经 stdin 传 ID。仅在 worker 中读取和解码，限制输入大小和像素，拒绝非文本/非图像和无效输入，文本保持原样，不将任意内容当标记。不得落盘、写日志或将原文放入命令参数。可复用现有 memfd。换行保留。
- 新请求、换页、删除与退出取消过期预览，排队只保留最新预览。列表 generation 与预览序号分开：同一行 A→B→A 也不能接受旧回执。操作队列不能被预览淹没或错误取消。

## 验收

- [x] AC-CP-01 异步数据层编译通过；满足上述取消、限量、错误隔离条件。
- [x] AC-CP-02 实际打开剪贴板。窄化左列，右侧按选中/hover 展示完整多行文本或按比例缩放的图像，移出回到键盘选择。独立滚动，底部元数据不跟随滚动。模式切换无残影。
- [x] AC-CP-03 只用私有 cliphist 与临时条目，验证换选、复制、删除、错误和回退。保存实拍及未验证部分；未经实测不宣称完成整个 AC-04。

[实拍、回读及证据范围](../docs/native-launcher/parity/README.md#剪贴板双栏)。集成时 Preview 增加缩略图、预览栅格尺寸，与原图尺寸分离；未改变列表 Row 的协议。
