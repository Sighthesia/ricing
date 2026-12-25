# Surface Owner Split Debugging

Diagnose regressions caused by moving a surface's visible owner without migrating its input, content, editing, and geometry responsibilities.

## The Five-Owner Model

Every interactive surface in Afloat Native carries five linked responsibilities:

| Responsibility | Question to answer | Native examples |
|---|---|---|
| Render owner | Which `Surface` / Noctalia `Node` paints the pixels the user sees? | `BarScene` (`native/bar.cpp`), `Flyout` (`native/controls.cpp`) |
| Input owner | Which `wl_surface` input region and `Hit`/`Region` list receive hover, clicks, drag, and focus? | `BarScene::Hit` (`native/bar.cpp`), `Flyout::Region` (`native/controls.cpp`), `Node::setHitTestVisible` |
| Real content owner | Which path builds live managed widgets instead of a fallback placeholder? | `Slot` builders in `native/bar.cpp`, normalized widget entries in `native/layout_edit.cpp` |
| Editing owner | Which path opens context menus, triggers layout moves, and persists changes? | `layoutActionPossible` / `applyLayoutAction` (`native/layout_edit.cpp`), `ConfigStore` |
| Geometry owner | Which path computes width, height, radius, and hover/morph expansion from active content? | `Slot` measurement and `SlotMotion` (`native/bar.cpp`), `mainRect` (`native/controls.cpp`) |

When the visible owner moves, walk all five rows across **normal mode**, **editing/layout mode**, and **expanded/alternate mode** before editing code.

## Failure Pattern

Moving a bar widget's visual body to a new host while leaving pieces of the old pipeline behind produces staged regressions:
- Hover expand/reset motion disappears because hover still targets the old `Hit` / `Node`.
- Right-click editing entry stops working because the new host lacks the `Target` / `Region` wiring to `layout_edit.cpp`.
- Layout editing shows a placeholder (`normalizeId` fallback) instead of the real managed slot chain.
- Reconnecting real content still leaves a stale fixed minimum width in the geometry path instead of content-driven sizing.

## Anti-Pattern vs. Best Practice

| Avoid | Do instead |
|---|---|
| Move only the rendered `Box`/`Label` tree to the new surface | Migrate render, input (`Hit`/`Region`), real content, editing hooks, and geometry together |
| Leave decorative or root wrappers hit-testable over real widgets | Call `setHitTestVisible(false)` on non-interactive wrappers/washes (`native/bar.cpp`, `native/controls.cpp`) so events reach the real content owner |
| Keep display-only fallback placeholders active in editing mode | Render the real managed widget chain during layout/editing mode |
| Retain legacy `std::max(oldMinWidth, contentWidth)` baselines after switching to content-fit | Compute target size from currently rendered content first, adding explicit min-width or hover deltas only when specified |

## Rules & Warning Signs

- Inspect content ownership before tuning animation or input code whenever the visible owner changed.
- Shrink or disable root-level catchers as specific interactive widgets become visible.
- Derive geometry from the content actually rendered in the current mode, not pre-migration content.
- **Warning signs**: a region paints visibly yet ignores right-click editing; an edit menu opens while the surface still shows placeholder content; width stays suspiciously fixed after switching to dynamic content; hover animates one owner while another owner renders.

## Debug Order & Verification Matrix

Walk in strict order: **1. Render owner → 2. Real content owner → 3. Geometry owner → 4. Input/editing owner.** If a defect survives step 2, inspect stale width baselines before touching animation tweens.

| Check | Expected signal |
|---|---|
| Normal display mode | Compact or fallback content appears only when intended |
| Editing / layout mode | Real managed widgets render and respond to `move-left` / `move-right` / `move-section` (`native/layout_edit.cpp`) |
| Geometry | Rendered width/height tracks active content with no stale fixed floor |
| Input | Decorative/root nodes have `setHitTestVisible(false)` where widget hits must win |
| Motion | Hover and morph `Tween`s drive the same visible node the user interacts with |

Verify each mode separately in disposable Niri (`isolated-niri-verify`) and confirm structured `mono_us=... event=...` traces match the active owner.
