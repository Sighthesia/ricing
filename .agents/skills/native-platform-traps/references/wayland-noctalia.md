# Wayland, Niri & Noctalia Traps

## 1. Wayland teardown callback use-after-free (`main.cpp`, `lock_daemon_main.cpp`)

- `WaylandConnection` is declared before `BarHost`, `Panel`, `Controls`, `bars`, `wallpapers`, and `Lock`. During normal exit or exception unwind, C++ destroys local objects in reverse order, so owners destruct *before* `WaylandConnection::cleanup()`.
- Any output/pointer/keyboard callback still registered on `WaylandConnection` fires into destroyed owners (e.g. `Devices::notifyOutputsChanged` SIGSEGV).
- Always declare an RAII `WaylandCallbackGuard` **after** all surface/service owners so its destructor clears every Wayland callback first.

## 2. Deferred flyout teardown during event dispatch (`controls.cpp`)

- A click or keypress inside a `Flyout` can invoke launcher/settings open, which synchronously calls `Controls::dismiss(true)`.
- Resetting `flyout` (`std::unique_ptr`) while still inside `flyout->pointer()` or `flyout->keyboard()` causes immediate use-after-free.
- Set a `flyoutDispatching` guard around dispatch and defer `flyout.reset()` until the dispatch frame unwinds.

## 3. Keep the Wayland `poll` loop strictly non-blocking (`main.cpp`)

- Never run sysfs reads, D-Bus synchronous calls, `fc-list`, Python bridges, or palette extraction on the main Wayland thread. Any blocking call freezes bar animations, pointer delivery, and compositor pings.
- Offload I/O to worker threads that publish immutable snapshots via mutex + `eventfd`/pipe polled in `main.cpp` (pattern used by `StatusSource`, `Devices`, `PaletteService`, `AppThemeService`, `ClockPlacementService`, `AppIndex`).

## 4. `wlr-layer-shell` protocol header C++ keyword clash (`panel.h`)

- `wlr-layer-shell-unstable-v1.xml` names a parameter `namespace`. Always wrap `#include "layer-shell.h"` with:
  ```cpp
  #define namespace layer_namespace
  #include "layer-shell.h"
  #undef namespace
  ```

## 5. Noctalia patches: external caret/IME & parallel text renderer

- **`noctalia-input.patch`**: call `Input::useExternalCaret(selectionColor)` on editors that render Afloat's own animated caret/selection (`panel.cpp`, `editor_feedback.h`). This suppresses Noctalia's internal blinking caret and exposes `caretLeft()`, `textLeft()`, `textStart()`, `textLength()` while preserving cursor stops, horizontal scrolling, and `text-input-v3` IME rect updates. Reset IME state when handing keyboard focus between overlays and text fields so abandoned preedit never replays as an `Escape` keypress.
- **`noctalia-text.patch`**: prepares a CPU-only `CairoTextRenderer` on a worker `std::future` during GL startup and binds GPU handles once on the render thread (`RenderContext::initialize(gl, prepared)`). Automatically falls back to main-thread slicing on `<2` CPUs or when `AFLOAT_PREWARM=0`.

## 6. Pango text measurement & subpixel stepping (`bar.cpp`, `panel.cpp`)

- Always call `label->measure(r)` **before** reading `width()`/`height()` or computing placement for dynamic/sweep glyphs; unmeasured labels return zero size.
- Position per-character sweep glyphs using Pango cursor stops (not naive byte or UTF-8 index multiplication) to preserve kerning and multi-byte UTF-8 baselines.
- Pango line boxes carry more vertical leading than QML `Text`; align baselines explicitly (see `Row::assign` in `panel.cpp` and `alignText` in `style.h`).
- Do **not** `std::round()` coordinates to logical pixels during smooth scrolling or slot morphing: on fractional-scale HiDPI outputs (e.g. `1.75×` at `90Hz`), logical rounding quantizes motion into `0/2/0/2` physical-pixel stutter, whereas Noctalia's `CairoTextRenderer::draw()` already calls `snapToBufferPixel` at physical buffer scale.

## 7. Niri layer semantics & same-layer z-order (`docs/niri-layer-rendering.md`)

- `LAYER_BACKGROUND` and `LAYER_BOTTOM` render **per-workspace** (they zoom and slide with workspace transitions).
- `LAYER_TOP` and `LAYER_OVERLAY` render **per-output** (fixed to the screen during workspace transitions).
- Setting `place-within-backdrop true` in Niri `layer-rule` removes a `Background` surface from normal settled views and composites it only in overview/workspace gaps.
- Two surfaces in the same layer have **no client-controlled z-order** — re-commits can flip which surface wins. Paint any overlapping edge decoration inside the surface that physically owns those pixels (never rely on creation order).
