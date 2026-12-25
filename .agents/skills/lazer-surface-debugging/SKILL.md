---
name: lazer-surface-debugging
description: "Use when an Afloat Native Wayland/Noctalia surface looks healthy in code yet misbehaves: wlr-layer-shell surface mapped yet blank, empty or stale wl_surface input region, hover/pointer starvation or stationary-pointer popup flicker, keyboard focus lost on reopen or text-input-v3 IME preedit replay, visible owner split breaking hover/edit/geometry, clipping or Pango measurement mismatch, or overflowing tray submenu failing hit-testing."
---

# Lazer Surface Debugging

Diagnostic map for Wayland `wlr-layer-shell` + Noctalia scene-graph surfaces whose state flags look healthy while pixels, pointer hits, focus, or clipping misbehave.

## First Checks

1. **Compositor mapping & pixels**: query Niri layers (`afloat-native-bar`, `afloat-native-controls`, `afloat-native-music-overlay`, `afloat-native`, `afloat-notification-center`, `afloat-native-notifications`, `afloat-native-wallpaper`):
   ```sh
   niri msg -j layers
   ```
   - Missing namespace → surface creation/configure/lifecycle issue (see `native-platform-traps`).
   - Present yet blank → sample with `grim` to distinguish transparent vs occluded pixels.
2. **Scene chain, input region & lifecycle truth** (check via `trace(...)` in `/tmp/afloat-native.log` or isolated `shell.log`):
   - **Noctalia chain**: `visible()`, `opacity()`, `hitTestVisible()`, `clipChildren()` from target `Node` up to root.
   - **Wayland input region**: `Surface::setInputRegion` / `wl_surface_set_input_region` (`event=bar_input_region` in `native/bar.cpp`, `Flyout::input` in `native/controls.cpp`); an empty region drops all pointer events.
   - **Lifecycle flags**: `open`, `closing`, `inPreferences`, `pinned` matching `zwlr_layer_surface_v1_set_keyboard_interactivity`.

## Route by Symptom

| Symptom | Reference |
|---|---|
| Visible surface moved to a new host, breaking hover motion, right-click editing, widgets, or content-driven width | [references/owner-split.md](references/owner-split.md) |
| Hover never fires, hover-opened flyout flickers while pointer stays still, overlay eats lower events, or inactive pages intercept hits | [references/pointer-starvation.md](references/pointer-starvation.md) |
| Input works on first open, then drops typing on reopen/page switch, or abandoned IME preedit replays on focus handoff | [references/focus-ownership.md](references/focus-ownership.md) |
| Text or slots clip despite sufficient max width, Pango glyphs drift, or size stays stuck at a transient value | [references/measurement.md](references/measurement.md) |
| Overflowing tray submenu paints outside primary column yet ignores hover/clicks, or fast sweeps smear a stale body | [references/overflow-hit-testing.md](references/overflow-hit-testing.md) |

## Ownership & Isolation Model

- **Five owners**: render (draws pixels), event (topmost hit-testable `Node` + `wl_surface` input region), content (real widgets), edit (context menu / layout actions), and geometry (bounds from content).
- **Single-variable A/B probes**: toggle `setHitTestVisible(false)` on one upper node (pointer theft), `setClipChildren(false)` on one ancestor (clip owner), or widen one `setInputRegion` rect (compositor vs scene rejection).
- **Related skills**: `native-platform-traps` (Wayland teardown, Niri layer ordering, Pango baseline, lock daemon), `isolated-niri-verify` (disposable Niri/Xvfb reproduction).
