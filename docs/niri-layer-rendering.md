# niri 分层渲染与圆角肩的滑动

日期：2026-11-24 · 分支 `lazer` · niri 26.04 (`8ed0da4`) · Quickshell · 代码位置 `modules/lazerbar/BarSeamFillets.qml`、`modules/lazerbar/SeamOcclusion.js`

## 它回答什么

bar 自由边的两个凹圆角肩（`BarSeamFillets`）画在**壁纸表面**上（Background 层），这样窗口能盖住它而不是被它压住。代价是：切换 workspace 时 bar（Overlay 层）不动，圆角肩却跟着 workspace 的视角过渡一起滑走。这份文档记录这个现象的成因、已排除的解法，以及为什么最终保持现状。

## 成因：niri 按层决定渲染粒度

| 层 | 渲染频率 | 是否随 workspace 动画移动 |
| --- | --- | --- |
| `Background` | 每个 workspace 一次 | 是，随该 workspace 的 `geo`/`zoom` 一起 `scale_relocate_crop` |
| `Bottom` | 每个 workspace 一次 | 是 |
| `Top` | 每个输出一次 | 否 |
| `Overlay` | 每个输出一次 | 否 |

所以 bar 在切换时纹丝不动，而画在壁纸表面上的圆角肩（以及壁纸本身）跟着滑。两条看起来就像"装饰掉队"。

## 已排除的解法

| 方案 | 实测结果 | 结论 |
| --- | --- | --- |
| `layer-rule { place-within-backdrop true }` 打在 `^afloat:wallpaper$` | 屏幕边缘条带从 33 种颜色退化为 **1 种**，且精确等于 niri 配置里的 `layout { background-color }` `#291814`；整面壁纸在正常视图里消失 | 不可用。backdrop 表面只在 **overview 和 workspace 之间的空隙**合成，settled 视图不画；它不是"钉住"，是"移出正常视图" |
| 把圆角肩挪到 bar 自己的 Overlay 表面 | 能钉住，但会画在窗口上面 | 退回当初被修掉的问题：任何挡住 band 的窗口（含刚打开、判定尚未跟上的那几帧）都会被糊上一道 bar 填充色 |

`place-within-backdrop` 另有前置条件：表面必须在 `Layer::Background` 且 exclusive zone 为 `DontCare`（Quickshell：`ExclusionMode.Ignore`），并且不接收输入。

## 决策

**保持现状（A）**：圆角肩随壁纸一起滑。三种代价里它最小——滑动只发生在几百毫秒的过渡里，而且肩和它脚下的壁纸是一起动的，视觉上是"桌面在动"，不是"装饰错位"。

若将来确实需要钉住，只能选上面第二行，并且必须同时保证遮挡判定对"窗口到达 band"零延迟——目前没有这个保证。

## 取证方法（可复跑）

1. 先在 `niri msg -j layers` 里确认表面存在且层位正确（缺 namespace = 从未 map，不是被遮挡）。
2. 找一条**只含被测表面**的窄带（避开窗口、bar、提示卡），触发一次 workspace 切换，同时连续抓帧：

```sh
# 终端 A
for i in $(seq 40); do grim -g "0,300 16x120" /tmp/f$i.png; done
# 终端 B（同时）
niri msg action focus-workspace 3
```

3. 判据：

| 现象 | 含义 |
| --- | --- |
| 帧间签名整体错位 | 表面跟着 workspace 几何走（Background/Bottom） |
| 窄带退化为单一颜色，且等于 `layout { background-color }` | 表面根本没被合成（`place-within-backdrop` 的典型症状） |
| 全部帧一致 | 钉住了（Top/Overlay），或这一轮没抓到中间帧 |

只抓一帧无法区分"钉住"和"恰好停在动画两端"，必须抓到中间帧。

## 相关实现约束（不重复记录）

- 遮挡判定：`modules/lazerbar/SeamOcclusion.js`，读焦点窗口所在列，不读整个 workspace（见 `services/NiriService.qml` 的 `windowRects.colIdx`）。
- 圆角肩由壁纸表面绘制的原因（同层表面无法互相定序）见 `AGENTS.md` 的 layer-shell 条目与 `BarSeamFillets.qml` 头注释。