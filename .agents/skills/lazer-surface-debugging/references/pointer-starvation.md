# Overlay Pointer-Event Starvation

Diagnose and fix cases where a visible node receives no pointer or hover events because another layer — either a Noctalia `Node` stacked above it or a Wayland `wl_surface` input region — intercepts them first.

## Two Failure Modes

Pointer delivery resolves in two stages: first the compositor picks the topmost `wl_surface` whose `wl_surface_set_input_region` contains the coordinate, then Noctalia's scene/hit-test picks the topmost interactive `Node` or `Region`.

1. **Static starvation**: an upper `Node` (a full-area backdrop, wash, dim layer, or outgoing transition layer) or an oversized `wl_surface` input region eats pointer motion before the inner control sees it. Symptom: inner hover never fires.
2. **Self-inflicted flicker loop**: a hover-triggered overlay (e.g. a `Flyout` in `native/controls.cpp`) covers the bar slot that opened it. The overlay's `wl_surface` steals `wl_pointer::enter` from the bar → bar trigger loses hover → close timer dismisses the overlay → bar regains hover → overlay reopens. Symptom: rapid open/close flicker while the pointer stays completely still.

## Checklist Before Touching Handler Logic

| Question | Why it matters |
|---|---|
| At the failing coordinate, which `wl_surface` owns the compositor input region? | Check `niri msg -j layers` and committed `setInputRegion` rects (`event=bar_input_region` in `native/bar.cpp`, `Flyout::input` in `native/controls.cpp`). |
| Inside that surface, what is the topmost hit-testable `Node` or `Region`? | Any upper `Node` without `setHitTestVisible(false)` (or an earlier `Region` match) consumes the event. |
| Does an open `Flyout` geometrically cover its trigger slot? | Covering the trigger creates a stationary-pointer flicker loop unless the overlay passes through over the trigger. |
| Does dismissal key off the trigger losing hover while the overlay sits over it? | Key hover-out dismissal off the overlay's own content region, never off the covered trigger. |
| Does a fullscreen layer-shell surface claim fullscreen input (`wl_surface_set_input_region(m_surface, nullptr)`) when only a card is interactive? | `nullptr` claims the entire surface; constrain `setInputRegion(rects)` to the visible card(s) unless click-away modal dismissal is intended. |

## Persistent Pages Variant (`native/right_sidebar.cpp`, `native/preferences.cpp`)

Panels that keep category/tab pages or outgoing transition bodies mounted to preserve scroll offsets or slide smoothly must remove inactive nodes from **both** rendering and hit-testing.

- Hiding a page with `setOpacity(0.f)` alone leaves it in the scene hit-test tree. Overlapping pages sharing viewport coordinates cause controls to respond only in a narrow strip or route clicks to a hidden category.
- For every inactive persistent page, apply both:
  ```cpp
  page->setVisible(isActive);
  page->setHitTestVisible(isActive);
  ```
- During cross-slide transitions (such as `outHeader`, `outBody`, `preservedTab` in `native/controls.cpp`, or decorative `dim` / `scrollShadow` layers in `native/preferences.cpp` and `progress*` / `bezel` nodes in `native/bar.cpp`), explicitly mark non-interactive layers `setHitTestVisible(false)` while they remain visible.

## Anti-Pattern vs. Best Practice

| Mode | Avoid | Do instead |
|---|---|---|
| Static overlays | Leaving decorative washes, dimmed backdrops, or outgoing slide bodies hit-testable | Call `setHitTestVisible(false)` on every decorative/outgoing `Node`; reserve hit-testing for active controls or intentional modal blockers |
| Hover-triggered flyout | Claiming fullscreen `wl_surface_set_input_region(surface, nullptr)` over the bar trigger | Pass explicit `vector<InputRect>` to `setInputRegion(...)` matching `mainRect` (+ `subRect` + bridge) when unpinned (`native/controls.cpp`), letting the bar trigger keep pointer events |
| Hover-out dismissal | Closing a flyout when the covered bar trigger loses hover | Drive dismissal from the flyout's own pointer/content region and explicit hover-out timer |
| Fullscreen reveal strip | Leaving full bar height interactive while collapsed (`native/bar.cpp`) | Commit only the `FullscreenReveal::stripHeight` edge strip in `Bar::syncInputRegion()` until revealed |

## Verification Strategy

1. **Locate the real owner by layer-by-layer presence logging.** Add temporary `trace(...)` lines on pointer enter/move at each stacked layer (compositor surface → root → container → control). The first layer that stops firing marks the thief.
2. **Prove with one A/B toggle.** Temporarily call `setHitTestVisible(false)` on the suspected upper `Node` or narrow one `InputRect`. If the inner control immediately responds, that exact layer was starving it. Revert if unchanged.
3. **Stationary-pointer flicker test.** Hold the pointer still on the bar trigger in `isolated-niri-verify`; a fixed flyout opens once and stays stable with zero repeated open/close traces.
4. **Verify pass-through and persistent pages.** Confirm coordinates outside the flyout card reach underlying surfaces, and when switching pages in `right_sidebar.cpp` / `preferences.cpp`, assert exactly one page has `visible() == true && hitTestVisible() == true` while inactive pages preserve scroll state. Remove temporary `trace(...)` probes before finalizing.
