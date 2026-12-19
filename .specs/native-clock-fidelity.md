# Native clock widget fidelity against the Quick bar clock

> **状态**：已实现并完成隔离验收。用户在 bar fidelity 包后反馈「时钟组件还有问题」。本包按 Quick `modules/bar/widgets/Clock.qml`、`RollingClockTime.qml`、`RollingDigit.qml` 以及 `SettingsService` 的 mono 字体解析，把 Native 顶栏时钟的排版、滚动数字动画、秒显示/秒表盘、字体设置与格式化补齐到与 Quick 一致；不改 Quick、不触碰真实配置与日用入口。

## 差异清单（Quick vs 改前 Native）

| 项 | Quick | 改前 Native |
|---|---|---|
| 时间行排版 | `RollingClockTime`：4/6 个 `RollingDigit` 竖条（每字 `ceil(advance("8"))` 宽、`round(16×scale×1.35)` 高、裁切窗），冒号单独居中；行宽 = `4×cell + colon (+ colon + 2×cell)` | 单个 `Label` 整串 `23:08`，无固定字格、无裁切窗 |
| 滚动动画 | 数字变化时数字带 0-9 竖排在 1.35× 高的窗口内滚动；小时 2400ms、分钟 1200ms、秒 300ms，OutCubic；目标数字 `textPrimary`，其余 `textMuted` | 直接换文本，无动画 |
| 秒显示 | `timeFormat` 含 `s` 时显示 `:ss`；滚动格式 `HH:mm`/`hh:mm` 无 `s` 时在 `m==0 || m==59` 的 top-of-hour 窗口临时显示 `:ss`（展开 160ms OutQuad） | 永远只按 `strftime` 静态显示，无 top-of-hour 窗口/展开 |
| 秒表盘 | `showSeconds && showDate` 时日期行左侧出现秒表盘：`max(8, round(11×scale))` 空心环（`barSubtitle` 1px 描边）、accent 指针（1×max(2,size/2-1)，300ms OutCubic 累计角度）、2.5px 中心点 | 无 |
| 垂直几何 | 两行按 Quick 的 line-box 契约居中：时间条高 `round(16×scale×1.35)`，日期行高 `ceil(FontMetrics(11×scale).height)`，日期框顶 `secondLineBoxTop=(widgetH-(2×dateH+1))/2+dateH+1`（两行框可轻微重叠，日期与其它双行部件对齐） | 用 Label 实际行高逐行叠加 + 1px，时间偏高 2px、日期偏低 2px |
| 字体与字号 | `monoFontFamily = clean(appearance.fontFixed, "monospace")`、`monoFontScale = clamp(fontFixedScale, 0.8, min(1.6, (barHeight-6)/34.8))`；时间 `round(16×scale)` 粗体、日期 `round(11×scale)` 常规 | 硬编码 `"monospace"`、16/11 |
| 日期色/描边 | `barSubtitle = shade(textPrimary,.82)` + 1px outline `barSubtitleOutline` | `withAlpha(text,.82)`，无描边 |
| 格式化 | 时间 `Qt.formatTime`、日期 `toLocaleString(Qt.locale(zh_CN/en_US), fmt)`（`Tr.qtLocaleName`） | 仅转换 `yyyy/yy/MM/dd/HH/mm/ss`，其余 Qt token 原样输出 |
| 宽度 | `max(timeSlotWidth, showDate ? dateWidth(+dialSlot) : 0) + 10`，右对齐距右 5 | 整串测量 +10（数字格宽/冒号/秒表盘槽未计） |

## 实现约定

- `native/bar_state.{h,cpp}`：`BarSettings` 增加 `monoFontFamily`、`monoFontScale`、`clockTimeQt`、`clockDateQt`、`clockRolling`、`clockHasSeconds`；完善 `qtFormatToStrftime`（`MMMM/MMM/MM/M/dddd/ddd/dd/d/HH/hh/h/mm/m/ss/s/AP/ap`，`hh/h` 按 Qt 无 AP 时 24 小时制映射 `%H`，`AP/ap` → `%p`）。`clockTimeFormat/clockDateFormat` 保持 strftime 结果供静态格式/日期使用。
- `native/bar.cpp`：
  - 时钟在 `BarScene` 内维护 `ClockDigit`（裁切节点 + 10 个数字 Label + 目标/当前位移/动画起止/时长），`layout()` 重建、`prepare()` 内 `advanceClock()` 推进 OutCubic 位移并置 `moving`；`sample()` 每秒（秒可见时）或每分钟（否则）刷新 `clockHour/Minute/Second`、`clockShowSeconds` 与日期，数字变化时原地重设目标启动动画（不重建布局），`showSeconds` 切换或日期/主题变化时置 `dirty` 重排。
  - 时钟占位 `ideal()` 按滚动数字格宽公式计算；绘制按 Quick 两行 line-box 公式定位；秒表盘在日期行左侧按 Quick 尺寸/配色绘制并累计角度动画。
  - `Battery/Brightness/Bluetooth/Network` 的 mono 读数同步改用 `config.monoFontFamily` 与 `round(11×monoFontScale)`（当前用户 `fontFixed=""`、`scale=1`，默认值与旧硬编码一致）。
  - `reconfigure()/applyStandalone()` 的 `visualChanged` 纳入新增时钟/字体字段。
- 验证：隔离 `lab-clock` 同配置（含 `HH:mm:ss` 与自定义 mono 字体/缩放）实拍 Quick/native 对照 + 跨分钟边界的 native 连拍确认滚动动画；复跑 lab-m7 candidate、managed、compat 回归；门禁 compile/tokens/inventory/diff-check。
- 不在本包：日期描边（Noctalia Label 无 outline 绘制，保留记录）；秒展开时整条顶栏宽度的 160ms 布局动画（Native 布局重排即时生效）；hover 日历弹层的日历主体（属其它包）。


## 验收记录（2026-12-20）

- 默认时钟对照（`lab-clock/runs/fc-real1`，同步宿主 fontconfig 至 `$XDG_CONFIG_HOME/fontconfig`）：Quick 与 Native 同分钟 `23:42`、`2026.12.19` 字形（`JetBrains Maple Mono`）、字重、两行垂直几何与宽度对齐。
- 秒表盘与滚动动画（`lab-clock/runs/roll-sec2`，`HH:mm:ss` 16 帧连拍）：秒表盘指针顺时针旋转（`49s→53s`），数字带在裁切窗内平滑滚动（旧数字 muted 滚出、目标数字高亮滚入）。
- 回归与门禁：`lab-m7` candidate 17/17、`lab-handoff` managed 18/18、`meson compile`、`scripts/check-theme-tokens.sh`、`scripts/native-inventory.py`、`git diff --check` 全部通过。
- 证据归档：`docs/native-launcher/shell/clock-fidelity.md`、`docs/native-launcher/shell/clock-fidelity.png`。
