# Layer-Shell Overflow Hit Testing & Submenu Clip Races

Diagnose and fix splits between compositor `wl_surface` input regions, Noctalia scene hit bounds, clip rects, and async tray submenu geometry (`native/controls.cpp`, `native/tray.cpp`).

## Failure Signature

- A flyout and its overflowing tray submenu paint visibly (`afloat-native-controls` in `niri msg -j layers`).
- Hover works across the primary column (`mainRect`), then drops to zero or flickers in the gap or submenu (`subRect`).
- State variables look healthy (`!closing`, submenu path non-empty, `Tray` entries loaded), or a second open works after async D-Bus rows have already populated.

Classify this separately from `references/pointer-starvation.md`: starvation is an upper layer stealing events; overflow hit-testing is a child or bridge gap falling outside either the committed Wayland input region or the scene's hit/clip geometry.

## Measure Three Layers Independently

Add temporary `trace(...)` lines in `native/controls.cpp` (`Flyout`) to inspect all three layers at the same coordinate:

1. **Wayland input region**: log every `InputRect` passed to `setInputRegion(input)` (`mainRect`, `subRect`, and the corridor bridge rect between them).
2. **Scene hit-test regions**: log `Flyout::regions` (`Region::rect`, `Action::type`) and the raw pointer coordinates `(px, py)` arriving in `Flyout::pointer()`.
3. **Scene node bounds & clips**: log `face`, `bodyLayer`, `sub` positions/sizes and `clipChildren()` states.

Interpret the result:
- Pointer receives `wl_pointer::leave` while crossing from `mainRect` to `subRect` → the `wl_surface` input region is missing the gap bridge or `subRect`.
- `Flyout::pointer()` receives motion, yet `hit()` returns null → the `Region` rect or scene container bounds are narrower than the visual submenu.
- `hit()` matches, yet rows are empty or wrong → check `Tray` D-Bus readiness (`native/tray.cpp`) and row mapping.

## Prescribed Pattern (`native/controls.cpp`)

Separate the **Wayland input region** from **visual columns and paint clips**:

- Keep the primary menu visual column (`mainRect`) at its design width and place the submenu (`subRect`) adjacent to it (`submenuLeft ? mainRect.x - w : mainRect.x + w`, or with the design gap).
- Commit `setInputRegion(input)` with the union of `mainRect.input()`, `subRect.input()`, and the **corridor bridge** rect spanning the gap between `mainRect` and `subRect` (4px corridor in `Flyout::rebuild()`). This keeps `wl_pointer` continuously inside the `wl_surface` during diagonal or slow traversal, preventing spurious `Leave` events.
- Keep `Flyout` pinned (`wl_surface_set_input_region(m_surface, nullptr)`) only when modal click-away is active; otherwise keep input strictly scoped to `mainRect` + `subRect` + bridge.

### The input canvas is not a paint clip or slide track

Widening a surface or container to hold an overflowing submenu creates a hidden hazard: anything deriving a **clip rect** or **slide distance** from the wide surface paints over desktop pixels outside the panel during animation.

- **`setClipChildren(true)` clips children to the clipping `Node`'s own rect.** Putting `setClipChildren(true)` on a sliding child trims its own descendants while still letting the child paint outside the panel. Place the clip on the **stationary frame ancestor** (`face->setClipChildren(true)`, `bodyLayer->setClipChildren(true)`, `sub->setClipChildren(true)` in `native/controls.cpp`) whose rect equals the painted column.
- **Derive slide distances from the committed design width (`mainRect.w`, `subRect.w`), never from live union/children bounds.** A live bound folds in the displaced child's offset, inflating subsequent hops so outgoing bodies never clear the panel edge.
- Mark outgoing layers (`outHeader`, `outBody`, `preservedTab`) `setHitTestVisible(false)` so they can never intercept pointer hits while sliding out.

### Enumerate every clip state — never guard with one flag

Keying a clip or width clamp off a single boolean misses narrow ~1-frame windows where another code path resets that flag while a stale outgoing body is still mounted (e.g. a fast sweep triggering a second tab/icon hop before the first slide finishes). Every single-hop trace looks clean; only rapid sweeps expose the smeared band.

- Enumerate **every** state that requires the bound — outgoing layer still mounted, tab/body replacement pending, reveal or submenu slide in flight — and assert each explicitly in the clip condition.

### Sticky fallback values must not cross an identity handover

A cached fallback height (`heldHeight` or previous menu height) that prevents jitter while one tray icon's D-Bus menu rows load asynchronously (`native/tray.cpp`) belongs strictly to that owner's identity.

- Carry sticky height only while the same tray item / flyout identity is refreshing.
- Drop the sticky value immediately when the owner identity changes (switching from icon A to icon B), falling back to the resting default height until icon B's rows arrive — never letting icon B inherit icon A's height around a 0px loading body.

## Common Failed Fixes

- Widening `setInputRegion` without adding the matching `Region` hit rects: Wayland delivers motion to `Flyout`, but `hit()` ignores the submenu.
- Widening `mainRect` instead of keeping `mainRect` and `subRect` separate: visually stretches the primary menu.
- Using the full `wl_surface` width or union input canvas as the clip rect or slide track: smears sliding bodies over adjacent desktop pixels.
- Removing the visual gap instead of adding the corridor bridge `InputRect`: breaks the `lazer-ui-style` visual contract while hiding the input-region gap.
- Treating healthy state flags (`!closing`, `sub != nullptr`) as delivery proof without measuring `Flyout::pointer()` and `setInputRegion`.

## Verification

1. Reproduce first-open, second-open, slow gap traversal, and rapid multi-icon sweeps in disposable Niri using `isolated-niri-verify` with `scripts/tray-dbus-fixture.py` (real D-Bus `StatusNotifierItem` + `DBusMenu` submenus).
2. Inspect `shell.log` (`mono_us=... event=...`) and `grim` captures to verify:
   - Primary column width stays fixed while submenu hover and clicks register across the gap and submenu rows.
   - Fast sweeps across icons never smear an outgoing body outside `mainRect` and never carry a previous icon's height onto the next icon.
3. Remove temporary diagnostic `trace(...)` lines and verify clean `meson compile`.
