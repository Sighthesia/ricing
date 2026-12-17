# 区域 1 奠基 · 壁纸背景层、双槽解码与圆形揭示（AC-14 壁纸部分）

> **状态**：实现规格与奠基包。只覆盖壁纸背景层（每输出 `LAYER_BACKGROUND` surface、主题地板、异步双槽纹理、五种填充模式、启动/实时圆形揭示、清空淡出、失败回退与多输出生命周期）。壁纸取色/配色同步（`ColorService`）、点击触发原点（`WallpaperService.revealOrigin`）、频谱/节拍与音乐覆盖层不在本包内。

## 1. 对照契约（Quick `WallpaperBackground.qml` / `WallpaperReveal.qml` / `*.js`）

| 项目 | Quick 行为 | Native 对应 |
| --- | --- | --- |
| 表面 | 每屏 `PanelWindow`，`WlrLayer.Background`、四边 anchor、`ExclusionMode.Ignore`、空 `Region` 点击穿透、透明 buffer | `WallpaperSurface : Surface`，`zwlr_layer_shell_v1_get_layer_surface(..., LAYER_BACKGROUND, "afloat-native-wallpaper")`，四边 anchor、size 0,0、`exclusive_zone=-1`、`setInputRegion({})`、`setHoldFirstFrameForPendingContent(false)` |
| 地板 | `Rectangle { color: Color.mSurface }`，首帧先于解码；`Behavior on color` 100ms 线性 | `Box` 满屏，暗色 `#1c1b1f`（Quick 默认 `mSurface`）/亮色 `#F2F0F5`（Quick `bgLight` 回退），100ms 线性过渡；独立启动首帧先绘地板再等待解码，托管接管则等到 settle 才提交首帧（见 2.4） |
| 解码尺寸 | `SlotLogic.sourceSize(w,h,dpr,budget)`：`ratio=max(1,dpr)`，`floor(w*ratio)×floor(h*ratio)`，超过 `8*1024*1024` 像素时同比 `sqrt(budget/(w*h))` 缩小并向下修整长边 | 同一算法；以 `AsyncTextureCache` 的 `targetSize = max(decodedW,decodedH)` 作方形长边上限（见边界） |
| 两槽 | `settledSlot`/`incomingSlot` 固定 0/1；提升只交换角色，不重赋 source；被释放槽在交换后清空 | 两个 `Slot` 持有 `ImageDecodeRequest`、`TextureHandle`、`ReadySubscription`；`promoteIncoming()` 同步交换角色并释放旧 settled 槽的缓存引用 |
| 填充模式 | `crop→PreserveAspectCrop`、`fit→PreserveAspectFit`、`stretch→Stretch`、`tile→Tile`、`center→Pad` | 单一 GLES2 `WallpaperProgram`：`crop` Cover、`fit` Contain、`stretch`、`tile`（`fract` 重复）、`center`（居中不缩放，其余露出地板）；`tile`/`center` 的平铺逻辑尺寸取 `TextureHandle.sourceWidth/sourceHeight`（原图像素，等价逻辑尺寸），与解码目标尺寸及分数缩放无关；UV 数学与 Noctalia `ImageProgram` 一致 |
| 启动揭示 | 首屏第一次转换：等待自身解码就绪后，3000ms `Easing.InQuad`（`t*t`），原点屏中心，半径到最远角 | 独立 `--shell`：首屏 configure 后首个 `WallpaperConfig` 走 boot 分支，同一时长/缓动/半径算法；托管接管：宿主已完成启动揭示，首帧直接 settled，无 boot 揭示 |
| 实时切换 | 480ms `Easing.OutCubic`，原点屏中心（无点击时） | 同一时长/缓动/半径算法；`startRevealAnimation` 统一入口 |
| 揭示 shader | `coverage = clamp(radius - distance(p, origin) + 0.5, 0, 1)`，只在圆外接框绘制，输出 `texture(...) * opacity * coverage` | `WallpaperProgram` 片元着色器用同一公式，reveal 节点尺寸/位置设为圆外接框∩surface，输出预乘 alpha |
| 提升/丢弃 | `promoteIncoming`：incoming 未 Ready 则 `discardIncoming`；否则交换角色、清空旧槽；`discardIncoming` 失败保持原图 | 同一状态机；解码失败保留 settled，boot 失败回退地板 |
| 中断与 A→B→A | 揭示中接到新路径先 `promoteIncoming()` 已解码的 incoming；目标等于 settled 则丢弃 pending 并恢复 opacity；空路径淡出 480ms OutCubic 到地板 | 同一分支；异步解码窗口内新增路径时丢弃未就绪 incoming 后启动新目标 |
| 减弱动效 | `settleDirectly`：无圆形直接提升；boot 分类 `empty/error/reduced-motion/unchanged/reveal` | 同一分类与直接提升；独立模式 `reducedMotion` 来自 `Look::reduce` / `AFLOAT_REDUCED_MOTION`，托管模式跟随宿主 `look:` 的 `reduce` 位 |
| 失败 | `imageFailed` 时 live 丢弃 incoming、boot 回退地板 | 槽 `Failed` 状态触发同一行为；输出 `trace` 事件；接管首帧阶段失败解锁首帧门（显示地板） |

## 2. Native 设计

### 2.1 纹理管线

- `native/wallpaper.{h,cpp}` 新增 `WallpaperSurface final : public Surface`，每 `wl_output*` 一个实例。
- `Impl` 直接使用共享 `AsyncTextureCache`（`AsyncTextureCache::acquire/subscribeReady/release`），不经过 `Image` 控件的 `ImageFit` 限制（后者缺 Tile/Center）。每槽保持 `active` 与 `retiring` 两个请求引用：同路径仅解码尺寸变化时旧纹理保持到新解码落地，路径变化时按 Quick 语义立即清空该槽。
- 解码工作全部在缓存线程；主循环只做纹理句柄交换、补间推进与提交。

### 2.2 渲染

- `WallpaperProgram final : public RenderExtension` + `ShaderProgram`（GLES2）实现一个程序同时承担槽绘制与揭示：uniform 含 `u_surface_size/u_texture_size/u_mode/u_opacity/u_reveal/u_radius/u_origin`。`u_surface_size` 为逻辑尺寸（`CustomDrawContext.surfaceWidth/surfaceHeight`），`u_texture_size` 为 `texture.sourceWidth/sourceHeight`（缺省回退解码尺寸），故 `crop/fit/stretch` 宽高比与 `tile/center` 平铺尺寸在 1.25× 等分数缩放下仍与 Quick 的逻辑坐标一致。
- `WallpaperLayerNode : CustomDrawNode` 两个实例：`settledLayer` 满屏绘制 settled 槽（opacity=`settledOpacity`）；`revealLayer` 在圆外接框内绘制 incoming 槽（`u_reveal=1`）。节点层级：`floor Box` → `settledLayer` → `revealLayer`。
- 顶点着色器与 `ImageProgram`/`RingProgram` 同约定（`to_ndc` 翻转 Y、像素坐标经 `u_transform`）；片元输出预乘 alpha（`rgb*a, a`），混合沿用帧开始时的 `PremultipliedAlpha`。
- shader 编译失败时 `WallpaperProgram` 标记失效并降级：不绘制揭示层，动画计时照常结束并提升，最终显示 incoming；不抛异常中断渲染循环。

### 2.3 状态机与驱动

- `setConfig()` 比较 `WallpaperConfig{path, mode, light, reducedMotion}`：路径变化走 `beginWallpaper(path, boot?)`；仅模式/明暗/减弱动效变化原地更新（模式即时作用于两槽，不重解码、不重播揭示）。接管首帧尚未 settle 时若路径再次变化，直接 `settleTakeover()` 最新路径，避免首帧门等待期间启动揭示动画而卡死。
- 首屏 configure 且宽高有效后才开始 boot 转换（`settledOnce` 置位）；空配置仅地板。
- `prepare()` 在 `UiPhase::Layout` 内用 `micros()` 推进 reveal（3000ms InQuad / 480ms OutCubic）、hide（480ms OutCubic）与地板色（100ms 线性），更新节点参数并 `requestRedraw()`；绘制进行中 `moving=true`，`onFrameCallbackDone()` 在 `moving` 时 `requestUpdate()` 维持帧循环。解码完成回调在主循环 `textures.dispatch` 中置槽状态并 `requestUpdate()`。
- 不逐帧修改 layer、anchor、surface 尺寸、输入区或 opaque；不销毁重建表面。

### 2.4 配置与宿主接入

- `BarSettings` 新增 `wallpaperPath`（默认空）与 `wallpaperMode`（合法值 `crop/fit/stretch/tile/center`，非法回退 `crop`），由 `BarSettings::project()` 读取 `appearance.wallpaperPath/wallpaperMode`。
- 独立 `--shell` 启动时从只读 `ConfigSnapshot` 取得初始壁纸，`wallpapersAllowed` 初始为真；首屏 configure 后走 boot 揭示（`wallpaper_start boot=1`，3s InQuad）。
- 托管 `--managed-shell` 采用接管协议，避免 Quick 与 native 同时绘制壁纸层：
  - 子进程 `mounted` 输出 `wallpaper:1`，并在收到宿主首条 `wallpaper:` 命令前**不创建**壁纸表面（`wallpapersAllowed=false`；宿主不订阅/旧宿主场景下 Quick 壁纸保持不变，零副作用）；首条合法命令后置 `wallpapersAllowed=true` 并立即创建各输出表面。
  - 宿主 `NativeBridge.qml` 仅在收到 `wallpaper:1` 后置 `wallpaperRequested`，以只读绑定 `SettingsService.appearance.wallpaperPath/wallpaperMode` 生成快照（非五模式归一为 `crop`），经 `Qt.callLater` 合并发布 `wallpaper:{"path":...,"mode":...}`；后续 Quick 设置变化（面板或外部文件重载）自动重发。reconcile 重置订阅状态，不改写 `settings.json`。
  - 子进程 `main.cpp` 校验 JSON（object、字符串 path/mode、mode 合法、path≤4096、无 NUL），更新配置并热作用到所有输出；非法行返回 `false` 仅拒绝该修订，不中断其他桥命令。宿主桥行长上限把 `wallpaper:` 纳入 64 KiB 桶，宿主发布同样以 64 KiB 上限丢弃超长快照。
  - 接管模式 surface 以 `takeover=true` 创建：`holdFirstFrameUntil(canMapStart)` 在首帧提交前拦截（不提交、不映射、不绘制地板黑帧），直到首屏 `configure()` 起始的当前路径 `settleDirectly` 纹理就绪（`canMapStart`）或解码失败；空路径直接解锁并显示地板。`configure()` 首次进入抑制 boot 揭示（`wallpaper_start boot=0 mode=... configured=...`），`settleTakeover()` 直接 settle，纹理就绪后提升并输出 `wallpaper_settled mode=...`，下一帧提交包含 settled 壁纸的首个 buffer，覆盖 Quick 下方的 `WallpaperBackground`；首帧提交完成后关闭接管分支标志，后续路径切换仍走 480ms 实时揭示。
  - 旧宿主（无 `wallpaper:1` 订阅/应答）与新子进程共存：子进程仅输出能力行，不建壁纸层；旧子进程（`1a72bba6`）不输出 `wallpaper:1`，新宿主不订阅、不发送，零 `reject`。
- `look:` 更新 `WallpaperConfig.light/reducedMotion`（地板色/减弱动效）；独立模式无宿主 `look` 时使用 `BarSettings::isLight(当前分钟)` 与 `AFLOAT_REDUCED_MOTION`；托管模式以宿主 `look:` 的 `reduce` 位为准。
- `main.cpp` 在 `shell && wallpapersAllowed && barsStarted` 后按 `wayland.outputs()` 维护 `wallpapers`：按 `wl_output*` 匹配复用/更新名称，输出移除回调内先于输出释放销毁对应表面；退出时先释放壁纸表面。

### 2.5 日志（不含路径内容）

- `wallpaper_output_added/removed/failed`、`wallpaper_start boot=<0|1> mode=<m>`（接管首帧为 `boot=0 mode=<m> configured=<0|1>`）、`wallpaper_settled mode=<m>`（`settleDirectly` 提升时）、`wallpaper_reveal_start boot=<0|1> duration_ms=<n> radius=<r>`、`wallpaper_reveal_done boot=<0|1>`、`wallpaper_failed boot=<0|1>`、`wallpaper_config mode=<m> configured=<0|1>`。

## 3. 验收与门禁

1. 隔离 Niri/Xvfb（实际输出 1280×800，1× 与 1.25× 分数缩放）私有会话实拍并亲自看图：
   - 独立启动揭示：地板首帧 → 中途圆 → 3s 后全覆盖（1.25× 圆居中填满）；与 Quick `shell.qml` 原版逐帧对照；
   - 五种模式 `crop/fit/stretch/tile/center` 与 Quick 对照（同图同分辨率，含 1.25× `tile` 周期 300px / `center` 420×300 逻辑尺寸对齐）；
   - 伪宿主实时切换 480ms OutCubic、中断提升、A→B→A 复用、清空 480ms 淡出到地板、再次设置恢复、无效载荷拒绝、失败保留旧图；
   - `AFLOAT_REDUCED_MOTION=1`（伪宿主）直接切换无圆；
   - 真实 Quick 宿主：`mounted` 后 `[native] wallpaper subscribed 1` → 接管首帧直达 settled（无二次揭示/无 native 黑地板帧）→ 切换 B 揭示 → `fit` 原地生效 → `tile` 切换 → 非法 mode 归一 `crop`；1.25× 同流程通过；`check-shell.sh --all` 退出码 0；
   - 伪宿主不回应 `wallpaper:1`：native 不建壁纸层，Quick 壁纸保留。
2. 旧版 `1a72bba6` 兼容回归：旧二进制在新宿主下不订阅 `wallpaper:1`、不收到 `wallpaper:` 命令、零拒绝、Quick 壁纸正常、`check-shell.sh --all` 退出码 0。
3. 不触碰日用入口（`qs -c afloat`、`binds.kdl`、`misc.kdl`、`Afloat/Native/mode`）、`lock-test.qml`、真实 `~/.config/afloat` 或宿主硬件。

## 4. 边界与后续

- **未做**：壁纸取色/`ColorService`、明暗跟随壁纸、生成 `colors.json`、点击原点触发（当前恒为屏中心，等价 Quick 无点击路径）、启动锁接管揭示、壁纸文件热重载（同路径内容变更不触发重解码）、概览遮罩与圆角接缝叠层、多输出热插拔实拍（代码按每 `wl_output*` 维护，隔离实拍仅单输出 1280×800）。
- 解码请求受 `AsyncTextureCache` 方形长边上限约束：宽高比与屏幕不一致的源图会比 Quick 的矩形 `sourceSize` 多解码至长边 `targetSize`（仍受屏幕预算限制）；屏幕同宽高比壁纸完全一致。
- 地板亮色为固定回退色，尚不读取 `colors.json` / 提取配色；待配色域迁移时替换为同一 `mSurface` 来源。隔离 Quick 会话未预置 `weather-cache.json` 时 `WeatherService.FileView` 会在首次读缺失缓存时打一条 WARN，与本包无关，测试夹具以空缓存文件模拟已有桌面。
- 托管接管只在首帧映射前拦截；Quick 宿主自己的 `WallpaperBackground` 仍在下方运行，其启动揭示在 native 首帧 settle 映射后即被完整壁纸覆盖（慢渲染隔离环境下可见 Quick 自有揭示先开始、native settled 帧后覆盖；无 native 地板黑帧）。若宿主快照长期为空路径，native 映射地板并保持覆盖。
- 独立模式运行时改壁纸仍依赖后续配置写入者/IPC 域；本包仅提供 `--shell` 启动读取与托管 `wallpaper:` 桥热更新。
