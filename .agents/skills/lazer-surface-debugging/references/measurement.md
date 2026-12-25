# Measurement, Pango Metrics & Clipping Debugging

Diagnose content truncation, edge clipping, or text drift when the theoretical maximum width looks large enough.

## Multi-Domain Sizing Checklist

Native Noctalia layout passes through six distinct size domains. A bug persists whenever you fix one domain while another still constrains rendering:

| Step | Size domain | What to check in `native/` |
|---|---|---|
| 1 | **Content** | Raw string, glyph set, icon count, or slot items being rendered |
| 2 | **Measured** | `label->measure(r)` output (`label->width()`, `label->height()`), Pango cursor stops (`measureTextCursorStopsScaled`) |
| 3 | **Preferred** | Computed slot/card target width (e.g. `Slot::width` in `native/bar.cpp`, `infoW` in `native/controls.cpp`) |
| 4 | **Target** | Budgeted/clamped final size after `fit(group, budget)` or `activeMaxWidth` / `mediaMinWidth` constraints |
| 5 | **Actual** | Live `Node::width()`/`height()` passed to `lazer::place(...)`, including animated `SlotMotion::w.current` |
| 6 | **Clip** | Every ancestor with `setClipChildren(true)` (`root`, `slotClip`, `face`, `bodyLayer`, `resultClip`, `scrollClip`) |

## Native Noctalia & Pango Traps

1. **Zero size from unmeasured `Label`**: Noctalia `Label` reports zero `width()`/`height()` until `label->measure(r)` runs with the active `Renderer`. Always call `label->measure(r)` before computing slot width, centering, or `lazer::place(...)`.
2. **Capping/eliding against transient animated width**: driving text elide, marquee activation, or spectrum band layout from an animated `Tween::current` width traps text at a stale intermediate size. Compute text caps and marquee thresholds against the **committed target width** (while letting visual clip/reveal track `SlotMotion::w.current`).
3. **Host clip boundary masquerading as content clipping**: when left/right edges clip worse as a capsule grows wider, suspect an outer ancestor's `setClipChildren(true)` before tweaking inner margins or paint guards.
4. **Pango vertical leading & sweep glyph stops**:
   - Pango line boxes carry taller vertical leading than raw cap-height; align baselines explicitly with `lazer::alignText(...)` (`native/style.h`) or baseline-aware row layout (`Row::assign` in `native/panel.cpp`).
   - Position per-character marquee/sweep glyphs using Pango cursor stops (`RenderContext::measureTextCursorStopsScaled`), never uniform byte or codepoint stride, so kerning and multi-byte UTF-8 stay aligned.
   - Avoid `std::round()` on coordinates during smooth scroll or slot morphs on fractional-scale HiDPI outputs (causes `0/2/0/2` physical-pixel jitter; `CairoTextRenderer::draw()` already snaps at physical buffer scale — see `native-platform-traps`).
5. **Stale measurement invalidation**: when dynamic slots, filter results, or font/scale settings change, bump the explicit dirty/revision flag (`chromeDirty`, `scene->dirty`, `listRevision`) so layout recomputes `measure(r)` and `place(...)` on the next frame instead of reusing stale widths.

## Anti-Pattern vs. Best Practice

| Avoid | Do instead |
|---|---|
| Fix only a max-width constant (`activeMaxWidth`) while an inner `Slot` or `clip` stays narrower | Log all six size domains in one `trace(...)` line to identify the exact constraining domain |
| Stack speculative inner padding or paint guards across multiple layers | Run a one-line A/B toggle: flip **exactly one** suspected `setClipChildren(true)` to `false` and compare visually |
| Read `label->width()` before `label->measure(r)` | Measure with the current `Renderer` first, then `place(...)` |
| Compute elide/overflow thresholds from transient `Tween::current` | Compute truncation thresholds from final committed target width; animate only presentation/clip |

## Rules & Warning Signs

- Treat screen width or `activeMaxWidth` as a ceiling, never as proof that the slot expanded to use it.
- If disabling one ancestor's `setClipChildren(true)` removes the artifact, widen or move that clip outward (or gate it strictly to morph/sweep states, as `slotClip->setClipChildren(clipElastic && (morphing || slotHasSweep(slot.key)))` in `native/bar.cpp`) instead of distorting the child.
- **Warning signs**: hardcoded fallback widths lingering in preferred-size math; clipping that reverses severity between narrow and wide slots; truncation disappearing after a hover, resize, or config reload (missing dirty invalidation); clipped descenders or misaligned CJK/Latin baselines.

## Verification

1. Add a temporary `trace(...)` printing `measured`, `preferred`, `target`, `actual`, and every clipping ancestor's `(x, y, w, h)` for the failing slot/card.
2. Prove the clip owner with a single `setClipChildren(false)` A/B capture (`grim` in `isolated-niri-verify`).
3. Test both narrow and wide content (including multi-byte UTF-8 and fractional scale if applicable) so text that fits within `target` renders without truncation and outer clips never shear edges.
4. Remove temporary `trace(...)` lines and confirm clean `meson compile`.
