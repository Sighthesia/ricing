---
name: lazer-motion-perf
description: "Use when diagnosing Afloat Native motion or frame-pacing issues: expand/collapse jank or fractional-scale stepping, compositor blur/input region lag, clip-before-reveal scissors, cold first-open stall, startup reveal interruption, trail wake clipping/freezing, marquee exit/interruption glitches, hover popup handoff stalls, or beat-synced spectrum clipping."
---

# 动效与性能参考

Afloat Native（C++23 / Noctalia v5.7.0）九类常见动效与帧节奏问题的机制和定位入口。

## 快速分诊

- **仅首次卡** → 冷路径预热（`cold-prewarm.md`）；**开机分几段卡 / 壁纸展开中断** → 启动调度（`startup-reveal.md`）。
- **每次都卡或分数缩放微抖** → 检查是否逐帧跨昂贵边界或对运动坐标 `std::round()`（`surface-resize.md`）。
- **运动方向不对称（收缩溢出、展开留空）、静止齐平** → 主场景时钟与 Wayland/合成器副层失步（`async-layer.md`）。
- **内容被矩形硬切或削平圆角** → reveal 时序早于宿主（`reveal-before-clip.md`）。
- **特定组件现象** → 标题切换（`marquee-exit.md`）、悬停弹窗交接（`popup-handoff-exit.md`）、指示条拖尾（`trail-wake.md`）、音乐频谱拍点（`beat-clock.md`）。

## 按症状路由

| 症状 | 机制 / 关键源码 | 参考文件 |
|---|---|---|
| 展开/收起掉帧，或 HiDPI 分数缩放滚动/变形微抖 | `zwlr_layer_surface_v1_set_size`、region 提交、运动中逻辑坐标 `std::round()` | [surface-resize.md](references/surface-resize.md) |
| 合成器 blur / input region 收缩溢出、展开留空 | 主副双层时钟、自归零速度前导、主时钟 SDF `RectNode`（`outerShadow`） | [async-layer.md](references/async-layer.md) |
| 表面生长时内容被矩形硬切或削平圆角 | 宿主 reveal 驱动可见性与 `setHitTestVisible`、`setClipChildren` 仅作 1px 兜底 | [reveal-before-clip.md](references/reveal-before-clip.md) |
| 首次打开启动器或首次大搜索卡，第二次流畅 | `TextPrimer`（`launcher_prime.h`）、`prepareFonts()`（`noctalia-text.patch`）、`afloat-native warm` | [cold-prewarm.md](references/cold-prewarm.md) |
| 开机分几段卡、壁纸/顶栏展开被打断或锁屏交接失步 | `main.cpp` `mono_us` 轨迹、`WallpaperSurface`、`PaletteService`、`barDeadline`/`standby_clear` | [startup-reveal.md](references/startup-reveal.md) |
| 指示条拖尾截断、冻结、跳变或首帧飞向 `y=0` | `native/launcher_motion.h` `launcher::Trail`（`160ms OutQuad` + `480ms OutSine`）与墙钟采样 | [trail-wake.md](references/trail-wake.md) |
| 顶栏长标题切换旧字消失/闪现、字形漂移或收窄截断 | `native/bar.cpp` `ghostHost` + `prevSlotW`、`SweepMode`、Pango cursor stops、恒速 `max(2000, overflow*18)` | [marquee-exit.md](references/marquee-exit.md) |
| 悬停弹窗扫过停死再抽走、重入或二级菜单闪回 | `native/controls.cpp` `Flyout` 退场与 `handoffT` 并行、`popup_resume` 原地反转、延迟挂载 | [popup-handoff-exit.md](references/popup-handoff-exit.md) |
| 频谱 beat wave 被掐断、节拍乱跳或随胶囊变形裁切 | `native/spectrum.cpp` PipeWire+`aubio` 直驱、`SpectrumView` `<85%` 保护、`bar.cpp` 同步 `sm->w.current` | [beat-clock.md](references/beat-clock.md) |

相关参考：`native-platform-traps`（Wayland/Noctalia/Pango/锁屏）、`isolated-niri-verify`（隔离 Niri 抓帧与 `scripts/native-lab/{sample,compare}.py`）。
