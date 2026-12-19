# 顶栏时钟与 Quick 对齐（隔离实拍验收）

在隔离 Niri 会话（同步宿主 `~/.config/fontconfig` 至 `$XDG_CONFIG_HOME/fontconfig`）中，使用与实机一致的真实配置桶拍摄 Quick 与 Native 顶栏时钟对照，并在 `HH:mm:ss` 格式下连拍验证秒表盘与数字滚动动画。

## 对照与动画证据

![Quick vs Native 默认时钟对照与 Native 滚动/秒表盘连拍](clock-fidelity.png)

- **上方两行（`fc-real1`，同分钟 `23:42`）**：上为 Quick，下为 Native。两者均解析为 `JetBrains Maple Mono`（Bold 16px / Regular 11px），两行垂直位置、字重、时间宽度与日期宽度对齐。
- **下方四帧（`roll-sec2`，`HH:mm:ss` 连拍）**：展示 `00:36:49 → 00:36:53` 的秒表盘顺时针旋转与数字带滚动过渡（第 2 帧清晰可见旧数字 `0` 呈 muted 向上滚出、目标数字 `1` 高亮从下方滚入裁切窗）。

## 回归与门禁

- `lab-m7` candidate：17/17 通过
- `lab-handoff` managed：18/18 通过
- 静态门禁：`meson compile`、`scripts/check-theme-tokens.sh`、`scripts/native-inventory.py` 比对、`git diff --check` 全部通过

## 已知差异（本包范围外）

- 日期行 `Text.Outline`（1px `barSubtitleOutline`）未绘制（Noctalia Label 无 outline）。
- 秒出现/消失时无 160ms OutQuad 顶栏宽度/表盘槽位补间动画（直接重排生效）。
- `top-of-hour`（分钟 0/59 自动展开 `:ss`）按 Quick 逻辑实现并代码复核，未在整点窗口实拍。
