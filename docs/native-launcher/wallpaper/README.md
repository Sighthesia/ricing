# 壁纸背景层、双槽解码与圆形揭示验证记录

对应规格：`.specs/native-wallpaper.md`（AC-14 壁纸部分）。取色与主题同步另见[壁纸取色与主题同步](color.md)。

## 验证环境与命令

- 隔离 Niri/Xvfb + 私有 D-Bus + 私有 PipeWire 端点 + 完全隔离的 `HOME`；实际输出 1280×800（1×）与逻辑 1024×640 / 渲染 1280×800（1.25× 分数缩放），未触碰真实 `~/.config/afloat`、日用启动入口或宿主硬件。
- 伪宿主驱动 `afloat-native --managed-shell`（私有协议管道）：覆盖接管首帧、五种模式、实时揭示、中断提升、A→B→A、清空淡出、明暗地板、失败保留、非法载荷拒绝、减弱动效、静默宿主不接管。
- 真实 Quick 宿主（`qs -c afloat` + `AFLOAT_NATIVE_MODE=desktop`，Niri 隔离会话）驱动 Quick `NativeBridge` 托管 `afloat-native --managed-shell`；夹具预置离线 `weather-cache.json` 并让系统 python 可见宿主 user-site 的 `cv2/numpy`，避免与本包无关的 `WeatherService`/`ClockPlacementService` 离线噪声。
- 同步运行旧版 `1a72bba6` 二进制（`artifacts/launcher-1a72bba6/afloat-native`）兼容回归，以及 1.25× 独立 `--shell` 启动揭示复核。

```bash
# 构建
cd source && source ../env.sh && meson compile -C ../neon-build/build -j 2

# 伪宿主（隔离会话）
AFLOAT_NATIVE=../neon-build/build/afloat-native scripts/isolated-session.sh \
  scripts/isolated-niri-run.sh --command \
  python3 ../wallpaper-lab/host.py ../wallpaper-lab/run-host-full2 full
# 同一命令分别以 reduce / silent 场景运行

# 真实 Quick 宿主（隔离会话，1× 与 AFLOAT_LAB_SCALE=1.25）
PATH=/usr/bin:/bin:$PATH \
PYTHONPATH=/home/Sighthesia/.local/lib/python3.14/site-packages:$PYTHONPATH \
AFLOAT_NATIVE=../neon-build/build/afloat-native scripts/isolated-session.sh \
  scripts/isolated-niri-run.sh --command \
  python3 ../wallpaper-lab/realhost.py ../wallpaper-lab/run-realhost-full4 full
# compat 场景使用 AFLOAT_NATIVE=../artifacts/launcher-1a72bba6/afloat-native

# 独立 --shell 启动揭示（1.25×）
AFLOAT_LAB_SCALE=1.25 AFLOAT_NATIVE=../neon-build/build/afloat-native \
  scripts/isolated-session.sh scripts/isolated-niri-run.sh --command \
  python3 ../wallpaper-lab/boot.py native ../wallpaper-lab/run-native-boot-125b \
  "$PWD/../wallpaper-lab/assets/wallA.png" crop
```

## 验收结果

- **W1 独立启动揭示（1.25×）**：`--shell` 启动日志 `bar_configure width=1024 height=48 scale=1.250`、`wallpaper_start boot=1 mode=crop`、`wallpaper_reveal_start boot=1 duration_ms=3000 radius=604`；首帧地板 `srgb(28,27,31)` → 圆盘扩大（约 0.65/1.45/2.25s 中心白色）→ 3.35s 全屏 `wallpaper_reveal_done boot=1` 与 `settled.png`。
- **W2 双槽状态机与模式（伪宿主）**：`wallpaper:1` 后首条 `wallpaper:` 命令创建表面并直达 settled（`wallpaper_start boot=0 mode=crop configured=1` → `wallpaper_settled mode=crop`，无 boot 圆）；随后 B 切换 480ms OutCubic 圆盘、C 中断圆盘、A→B→A 复用瞬回、清空 480ms 淡出至地板 `srgb(28,27,31)`、`look:` 明暗地板 `srgb(242,240,245)`、缺失图片保留 B、非法 mode/超长 path 返回 `reject:1:13/14` 不中断桥；`AFLOAT_REDUCED_MOTION=1` 时 A/B/broken 全部直接 settle 无圆且失败保留 B。
- **W3 托管接管首帧无黑帧/无双揭示（真实 Quick 宿主）**：`[native] mounted desktop v1 1` → `[native] wallpaper subscribed 1` → `event=wallpaper_start boot=0 mode=crop configured=1`（5779.523）→ `event=wallpaper_settled mode=crop`（5779.691）；帧采样显示 Quick 自有启动揭示在 frame-021..024 由 1.0% 增至 35.8%（均值），native settled 映射后 frame-025 起直接为完整 A（50.77%，与 `host-initial.png` 一致），未出现 native 地板黑帧或第二轮揭示。
- **W4 托管热同步与模式（1× 与 1.25×）**：真实宿主修改 `settings.json` 后 Quick `NativeBridge` 重发快照，`host-switch-B` 触发 480ms 圆盘并落定 B；`mode=fit` 原地生效（B 画面上下留出地板条、无重解码/无揭示）；`wallA tile` 触发揭示并呈现按原图逻辑尺寸平铺的 A；`mode=bogus` 归一为 `crop`，`host-bogus-mode.png` 与 `host-initial.png` 栏下区域 RMSE 为 0。1.25× 同流程日志 `bar_configure width=1024 height=48 scale=1.250`、`wallpaper_reveal_start ... radius=604`，四态实拍正常。
- **W5 旧宿主/旧二进制兼容**：伪宿主在 `wallpaper:1` 后不回应 `wallpaper:` 时，native 不创建壁纸表面（日志无 `wallpaper_output_added` / `event=wallpaper_*`，`silent-no-takeover.png`）；旧版 `1a72bba6` 二进制在新宿主下正常挂载（`[native] mounted desktop v1 1`），不订阅 `wallpaper:1`、收不到 `wallpaper:` 命令，Quick 自有壁纸正常显示（`old-quick-wallpaper.png`），`scripts/check-shell.sh --all` 退出码 `0`。
- **W6 整洁门禁**：新二进制真实宿主全流程与旧版兼容运行中，`scripts/check-shell.sh --all` 均退出码 `0`（`no QML errors, no service failures`，见 [`gate.txt`](gate.txt) / [`old-gate.txt`](old-gate.txt)）。
- **W7 隔离与边界**：全程临时 `HOME`/私有会话/私有总线，未修改日用入口、`binds.kdl`、`misc.kdl`、`Afloat/Native/mode`、`lock-test.qml` 或真实配置；点击原点仍留待后续。壁纸取色与主题同步已由[壁纸取色与主题同步](color.md)（`native/palette.*`、`palette:1` 桥、独立 `--shell` 提取/预设/缓存与托管真实宿主）补齐；频谱/节拍与音乐覆盖层见 shell 目录的 [spectrum-beat](../shell/spectrum-beat.md) 与 [music-overlay](../shell/music-overlay.md)。

![真实 Quick 宿主：接管首帧、B 揭示、B fit、A tile、非法 mode 回退](realhost-full.png)

左起第一行：`host-initial`（接管直达 settled A）、`host-switch-B` 120ms/260ms 圆盘、`host-B-settled`；第二行：`host-B-fit`（fit 留边）、`host-tile-A` 150ms/650ms、`host-bogus-mode`（归一 crop）。

![伪宿主：状态机、模式、清空、地板与失败回退](fakehost-full.png)

上排：A 接管 settled、B 揭示 120ms/260ms、B settled；下排：C 中断圆盘、清空落定地板、亮色地板、失败保留 B。

![减弱动效直接切换](fakehost-reduce.png)

左起：A settled、B settled（无圆）、失败后保留 B。

![1.25× 分数缩放真实宿主](realhost-125.png)

左起：A crop、B fit、A tile settled、非法 mode 归一 crop。

![旧版 1a72bba6 兼容](old-quick-wallpaper.png)

完整时序与逐项判据见 [`trace.txt`](trace.txt)。
