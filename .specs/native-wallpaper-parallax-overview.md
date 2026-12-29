# Native Wallpaper Parallax & Overview Blur

## Goal
Implement workspace/column wallpaper parallax and full Quickshell-parity Niri overview backdrop blur in Afloat Native (`afloat-native --shell`).

## Hard Constraints & Design Decisions

### 1. Wallpaper Parallax (`WallpaperSurface` in `native/wallpaper.{h,cpp}`)
- **Primary horizontal parallax (on by default)**:
  - Driven by Niri IPC (`niri.workspaces` + `niri.windows`), independently per Wayland output (`outputName`).
  - Column 1 (and empty workspaces with no tiled windows) maps to progress `0.0` (leftmost edge of wallpaper).
  - Column `N` (`N = appearance.wallpaperParallaxSpan`, range `2..8`, default `4`) maps to progress `1.0` (rightmost edge of wallpaper); columns `> N` clamp at `1.0`.
  - Stacked windows in the same column do not change column index; focusing a floating window (`pos_in_scrolling_layout == {~0u, ~0u}`) retains the workspace's last tiled column instead of snapping back.
  - Switching workspaces glides horizontally to the target workspace's active tiled column.
- **Optional vertical workspace parallax (off for non-overflowing wallpapers by default)**:
  - Controlled by `appearance.wallpaperParallaxVertical`: `"auto"` (default) | `"off"` | `"on"`.
  - Workspace `idx = 1` maps to `0.0` (top edge), `idx >= N` maps to `1.0` (bottom edge).
- **Auto-overflow parallax in `crop` mode**:
  - When `appearance.wallpaperParallax` is enabled (`true`) and `wallpaperMode == "crop"`:
    - Any axis where the image naturally exceeds the output aspect ratio (`baseScale < 1.0 - 0.008`, accounting for fractional-scale rounding such as `2880x1800` vs `1645x1028`) automatically pans across its full natural extent (`0.0..1.0`) without adding extra zoom if natural overflow already meets `minZoom`.
    - For vertical axis: `"auto"` activates ONLY when `baseScale.y < 0.992` (zero artificial Y zoom); `"on"` forces vertical parallax with at least `minZoom`; `"off"` disables vertical parallax even on tall wallpapers.
    - For horizontal axis: uses natural overflow and guarantees at least `minZoom = 1.0 + appearance.wallpaperParallaxZoom` (default `0.15`, range `0.0..0.30`). Setting `wallpaperParallaxZoom = 0` limits parallax strictly to naturally overflowing axes with zero artificial zoom.
- **Other wallpaper modes**:
  - `stretch`: zooms active axes by `minZoom` and pans `[0, 1]`.
  - `tile`: seamless infinite UV pan without zoom (default stride `max(minZoom - 1, 0.15)`).
  - `fit` / `center`: subtle framed shift over theme floor without cropping.
- **Motion & Power Saving**:
  - Uses `lazer::Spring` (`horizontal: damping=0.90, stiffness=220`, `vertical: damping=0.88, stiffness=250`), C1 velocity-preserving on rapid switches.
  - Initial Niri snapshot jumps directly without spurious startup slide.
  - When `reducedMotion` (or battery energy saving motion off) is active, or `wallpaperParallax == false`, parallax disables cleanly (centered `0.5`, zero extra zoom).
  - Zero redraws when settled (`moving == false`).

### 2. Overview Backdrop Blur (`OverviewBackdropSurface` in `native/wallpaper.{h,cpp}`)
- **100% Quickshell parity (`OverviewBackgroundWindow.qml`)**:
  - One `ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND` surface per output with namespace `"afloat-overview-backdrop"`, full-screen anchored, `exclusive_zone = -1`, empty input region (`setInputRegion({})`), matching existing Niri `layer-rule { match namespace="^afloat-overview-backdrop$"; place-within-backdrop true; }`.
  - Mapped ONLY when `appearance.overviewBackground == true`; destroyed immediately when disabled (zero decode, zero VRAM).
  - Centered static framing (matching Quickshell); supports all 5 `wallpaperMode` values.
- **4 `settings.json` keys (exact Quickshell schema & defaults)**:
  - `appearance.overviewBackground` (`bool`, default `false`)
  - `appearance.overviewBackgroundSolid` (`bool`, default `false`)
  - `appearance.overviewBackgroundBlur` (`float`, `0.0..1.0`, step `0.05`, default `0.4`)
  - `appearance.overviewBackgroundTint` (`float`, `0.0..1.0`, step `0.05`, default `0.5`)
- **GPU Blur Pipeline**:
  - Reuses the exact same `AsyncTextureCache` decode request as `WallpaperSurface` (zero duplicate decode / texture memory).
  - Half-resolution ping-pong `RenderFramebuffer` pair managed inside a `RenderExtension` (safe EGL context teardown & graphics-reset handling).
  - Uses Noctalia's built-in separable Gaussian `BlurProgram` (`drawFramebufferBlur`), radius scaled `0..32` FBO px (`sigma` up to `32` logical px, matching Qt `MultiEffect blurMax=64`), seamless crossfade from `0..0.06` to avoid sharpness jump.
  - Cached: FBO blur passes run only when texture, mode, blur value, surface size, or floor color changes.
  - Smooth `100ms` (`lazer::fast`) `OutCubic` transitions on `blur` and `tint` (snaps in `reducedMotion`).
  - Solid mode renders opaque `mSurface` floor + `mSurface` tint overlay and releases wallpaper texture/FBOs.

### 3. Settings UI (`native/standalone_prefs.cpp`)
- Under `0 · 外观`:
  - Parallax rows right after `wallpaperMode`: `壁纸视差` (toggle), `纵向工作区视差` (choice: `仅超界自动` / `关闭` / `始终开启`), `视差跨度` (slider `2–8 列`), `最小放大留边` (slider `0%–30%`), with clean linked enablement & hints.
  - Overview rows matching Quickshell linkage & hints: `概览背景` (toggle), `概览纯色背景` (toggle), `概览模糊` (slider `0%–100%`), `概览着色` (slider `0%–100%`).

## Acceptance Criteria
- [x] **AC-01**: Build succeeds cleanly (`meson compile`) with zero warnings/errors across all 4 binaries (`201/201` targets).
- [x] **AC-02**: `BarSettings::project` reads all 4 parallax + 4 overview keys with exact defaults and clamping; `--inspect-config` passes and `ConfigStore` preserves unknown JSON keys (`customPreserveKey`).
- [x] **AC-03**: Native settings panel exposes all 8 appearance controls with linked disabled states and persists changes via `settings.json` (visually verified in `settings_appearance.png`).
- [x] **AC-04**: Wide (`2560x800` on `1280x800`) wallpaper in `crop` mode starts at left edge on column 1 and pans smoothly to right edge at column `span=3` (`BGR [151.8,165.2,58.6] -> [197.8,100.8,57.4] -> [115.8,203.6,222.4]`), right-side-up (`top=159.4 > bot=39.8`), zero extra zoom when natural overflow >= `minZoom`, no black borders.
- [x] **AC-05**: Tall (`1280x2000`) wallpaper in `crop` mode with default `wallpaperParallaxVertical="auto"` automatically pans vertically from top edge (`ws1=[160,30,230]`) to bottom edge (`ws3=[40,230,90]`), while exact-aspect `1280x800` stays fixed vertically (`diff=0.00`).
- [x] **AC-06**: `wallpaperParallaxVertical="on"` enables vertical parallax on `1280x800` (`diff=28.75`); `"off"` disables vertical parallax on tall wallpaper (`ws1 == ws3 = [240,200,30]`); `wallpaperParallax=false` and `reducedMotion=true` disable parallax cleanly.
- [x] **AC-07**: Floating window focus (`diff=0.00`) and same-column stacked window focus (`diff=0.00`) do not cause spurious horizontal parallax jumps.
- [x] **AC-08**: When `overviewBackground=false`, no `afloat-overview-backdrop` layer exists in `niri msg -j layers`.
- [x] **AC-09**: When `overviewBackground=true`, `afloat-overview-backdrop` is mapped in `Background` layer with `place-within-backdrop` rule active; opening Niri overview displays blurred + tinted wallpaper behind workspace tiles (verified via `grim`).
- [x] **AC-10**: `overviewBackgroundSolid=true` renders uniform solid `mSurface` backdrop (`spatial_std=0.000`); toggling `overviewBackground` off cleanly unmaps the surface and frees GPU resources.
- [x] **AC-11**: `overviewBackgroundBlur` = `0.0` (`lap_var=212.5, edge_grad=60.0`) vs `0.4` (`lap_var=0.3, edge_grad=26.0`) vs `1.0` (`edge_grad=12.0`) produces monotonically smoother blur, right-side-up orientation, and `tint=0.6` darkens toward `mSurface`.
- [x] **AC-12**: Clean teardown on `SIGTERM` (`rc=0`, `event=exit`, zero shader/GL errors). *(Unverified boundary: physical multi-output hotplug was reviewed in `main.cpp` output lifecycle callbacks; isolated Niri runs single `winit` output.)*
- [x] **AC-13**: Adaptive parallax mode (`appearance.wallpaperParallaxMode="adaptive"`) scales percentage smoothly by actual tiled column count and effective occupied workspace count (`2 cols`: `col 1 -> 0%`, `col 2 -> 100%`; `3 cols`: `col 2 -> 50%`; `2 effective workspaces`: `ws 1 -> 0%`, `ws 2 -> 100%`).
- [x] **AC-14**: Single column or single effective workspace (filtering Niri's trailing empty workspace) honors `appearance.wallpaperParallaxSingleAlign`: `"start"` anchors at left/top (`0%`), `"center"` centers at `50%` (verified on both wide horizontal and tall vertical auto-overflow wallpapers).
- [x] **AC-15**: Native Settings sidebar renders `wallpaperPreview` right below `壁纸显示`, visually distinguishing active displayed viewport (clear + 2px accent frame), parallax-reachable area (medium dim + 1px white outline), and permanently cropped strips (deep dim), plus letterbox/pillarbox floor preview in `fit` mode.
- [x] **AC-16**: Changing wallpaper path, display mode, parallax mode/alignment/zoom, or active Niri column/workspace updates the sidebar wallpaper preview live without flicker; `视差跨度` disables cleanly with explanatory note in adaptive mode.
- [x] **AC-17**: Pure defaults (without explicit `wallpaperParallax*` keys) activate `parallax=true`, `parallaxMode="adaptive"`, `parallaxSingleAlign="center"`, `parallaxVertical="auto"`, and adaptive overscan zoom (`1 col -> 0%` full uncropped `border=250.0`; `2 cols -> +8.25%` `delta=16.78`; `4 cols -> +15%` `delta=28.71`), spring-animated smoothly in `WallpaperSurface`.
- [x] **AC-18**: Settings sidebar wallpaper preview displays concise 2-row metadata below the canvas: source resolution + simplified aspect ratio (`原图 2560×800 (16:5)` / `屏幕 16:10`) and active desktop display area + percentage/slice (`显示 1280×800 · 50%` / `横向 25%–75%`, `显示 1182×739 · 85%` / `留边 +8%`, etc.), visually verified across wide, matched 1-win/2-win, and tall captures.
