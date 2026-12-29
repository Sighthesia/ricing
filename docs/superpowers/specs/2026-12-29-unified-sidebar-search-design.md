# Unified Left/Right Sidebar Architecture, Collapsible Settings Categories & Cross-Page Search Design

**Date**: 2026-12-29
**Status**: Approved — 2026-12-29
**Target**: Afloat Native (`native/`, C++23 / Noctalia v5.7.0 / `wlr-layer-shell-unstable-v1`)

---

## 1. Intent & Why

Afloat Native currently implements its left and right sidebars with two completely different architectures:

- **Right Sidebar** (`native/right_sidebar.{h,cpp}`, `native/right_sidebar_pages.cpp`) is an independent, right-anchored multi-page layer-shell surface (`afloat-notification-center`). It uses a non-blocking dynamic input region, `ON_DEMAND` keyboard interactivity, a collapsible rail (`170px ↔ 70px`) hosting 6 top-level pages (`通知 / 音频 / 网络 / 蓝牙 / 电池 / 日历`), an inline expandable sub-menu under the active page synced to viewport visibility, and collapsible/reorderable full-bleed `48px` category sections. Its `52px` top band is a static page title with no search.
- **Left Settings Panel** (`native/preferences.{h,cpp}`) is embedded inside the full-screen Launcher overlay (`Panel` in `native/panel.cpp`). It grabs full-screen pointer input and `EXCLUSIVE` keyboard focus, monopolizes the left rail by placing the 6 settings categories directly as top-level rail items (preventing the left sidebar from hosting any other top-level pages), keeps all categories permanently expanded with dark dim overlays on inactive sections, and owns the only `52px` top search bar.

**Why change now:**
1. **Liberate the left sidebar from being exclusively hardcoded for Settings** so that both screen edges share the exact same multi-page sidebar container, visual rhythm, and non-blocking desktop ergonomics—starting with Settings as the first registered page on the left and ready for additional pages later.
2. **Make Settings' 6 sub-categories collapsible** with the same header, rail sub-menu, viewport sync, and drag-reorder semantics as the right sidebar.
3. **Bring the top search bar to both sidebars**, upgraded to support **cross-page search with selectable scope** (`全部` or any single page) so users can find notifications, devices, Wi-Fi networks, calendar events, power controls, or settings from one consistent top bar.

---

## 2. Goals, Non-Goals & Anti-Goals

### Goals
1. **Single shared sidebar shell (`SidebarShell`)** driving both `LeftSidebar` (`Edge::Left`) and `RightSidebar` (`Edge::Right`) with mirrored edge anchoring, two-layer OutQuint/InQuad reveal, dynamic input region, collapsible rail (`170px ↔ 70px`), expandable active-page sub-menu, collapsible & drag-reorderable category sections, stagger page-switch wave, slide-in sub-drawer host, bottom contextual rail action slots, and unified top search.
2. **General-purpose `LeftSidebar`** managed independently of `Panel` by `Controls`, anchored to the left edge (`afloat-left-sidebar`), shipping with 1 registered top-level page (`"settings"`) whose 6 sub-categories (`外观 / 顶部栏 / 通知 / 操控 / 电源 / 组件`) appear inside the expandable rail sub-menu and as collapsible content blocks.
3. **Full fidelity for Settings controls inside the new `SettingsPage`**: retain all existing controls and behaviors (sliders + `SliderTick`, toggles, inline-expanding choice dropdowns, IME text inputs, theme/preset swatch cards, live wallpaper parallax preview, crescent revert-to-default buttons, double-click slider knob reset, `ConfigStore` direct writes, live `reloadStandalone` updates without breaking active drags/dropdowns).
4. **Unified top search bar with selectable scope**:
   - Replaces RightSidebar's `52px` title band with the shared `52px` full-bleed `look.railInk` search bar.
   - Multi-page sidebars (`pages.size() >= 2`) reveal a `30px` segmented scope strip (`全部` + every registered page) beneath the search bar when search is focused or has a query, showing live per-page hit counts. Single-page sidebars (`pages.size() == 1`, i.e. LeftSidebar today) keep the scope strip hidden (`0px` height) and automatically gain it once a second page is registered.
   - `全部` scope performs cross-page search across all pages in that sidebar and renders collapsible per-page hit groups; selecting any single page scope performs live in-place filtering of that page's real collapsible sections and controls.
5. **Non-blocking coexistence**: `LeftSidebar` and `RightSidebar` do not dim or capture clicks outside their visible panel bounds and may stay open simultaneously on wide displays.

### Non-Goals
- Designing or implementing additional pages for `LeftSidebar` beyond `"settings"` in this iteration.
- Modifying legacy Quickshell QML (`modules/lazerbar/`, `shell.qml`) or removing rollback compatibility for `--managed-launcher` / `--managed-shell`.
- Changing external IPC wire format or existing routes (`settings.toggle`, `native.preferences`, `settings.reducedMotion`, `settings.setReducedMotion`).
- Cross-sidebar search (searching RightSidebar data from LeftSidebar or vice versa).
- Touching `afloat-native-lock`, `afloat-native-pam`, `Flyout`, or `Bar` visuals.

### Anti-Goals
- **No full-screen pointer grab or dim scrim on `LeftSidebar`**: opening Settings must not block interacting with desktop windows or the opposite sidebar.
- **No silent stealing of desktop keyboard input on open**: sidebars open in `ON_DEMAND` keyboard interactivity and escalate to `EXCLUSIVE` only while a text input (top search or inline field) is focused.
- **No duplicated sidebar chrome**: rail animation, sub-menu viewport tracking, section collapse/drag-reorder, and search/scope state must live in one shared implementation, not forked across left and right files.
- **No regression to RightSidebar behaviors**: preserve notification toss-up/parabolic fling (`360px` inner reserve), staggered clear-all, audio/network/bluetooth sub-drawers, battery charts, calendar rolling clock digits, and existing RightSidebar config keys.

---

## 3. Constraints

- **Stack & Toolchain**: C++23, pinned Noctalia v5.7.0 (`e0a4374110154eda3c0d012f70a4e375f0f33a27`), Meson build (`native/meson.build`), existing Noctalia patches (`noctalia-input.patch`, `noctalia-text.patch`, `noctalia-glow.patch`).
- **Wayland / Niri invariants**:
  - `WaylandCallbackGuard` teardown order preserved; `layer-shell.h` namespace macro guard preserved.
  - Every `zwlr_layer_surface_v1_set_keyboard_interactivity` transition pairs with `wl_surface_commit`; closing resets to `NONE` and calls `m_connection.stopKeyRepeat()`.
  - `text-input-v3` IME (`TextInputService`) enforces a single focused editor per surface and clears preedit on focus handoff/close (no replayed `Escape` or stale text on reopen).
  - Non-blocking Wayland `poll` loop (no synchronous I/O on the main thread).
- **Visual & Token System**: Strictly follow `native/style.h`, `native/feedback.h`, `native/ui_controls.h`, and `lazer-ui-style`:
  - 5-level surface ladder (`railInk < control/search < face < panelBg < section`) in both dark and light themes, including wallpaper-adapted palettes.
  - Shared tokens: `sectionHeaderH = 48`, `sectionHeaderIconSize = 16`, `sectionHeaderInset = 16`, `sectionHeaderTitleSize = 16`, `sectionGap = 4`, `cardRadius = 6`, `choiceRadius = 5`, `settingsSlide = 600ms`, `slowMs = 240ms`, `medium = 160ms`, `fast = 100ms`, `Ease::OutQuint`, `lazer::Pulse`, `lazer::SliderTick`, `lazer::reducedMotion()`.
- **Config Compatibility**:
  - Keep existing RightSidebar keys (`ui.notificationCenterSidebarExpanded`, `ui.sidebarSectionLayoutJson`) intact.
  - Add symmetric LeftSidebar keys (`ui.leftSidebarExpanded`, `ui.leftSidebarSectionLayoutJson`) and collapse persistence (`ui.leftSidebarCollapsedSections`, `ui.rightSidebarCollapsedSections`) using targeted `ConfigStore::update("settings", ...)` merges (never clobbering unrelated keys).
  - Keep `power_policy.h` energy/charge invariants untouched.
- **Managed Rollback Safety**: Keep `--managed-launcher` / `--managed-shell` compiling and functional (legacy `PreferencesPage` path inside `Panel` stays guarded by `index.managed`).

---

## 4. Approaches Considered

### Approach A — Unified `SidebarShell` Base Driving Mirrored Left & Right Instances *(Chosen)*
Extract the proven sidebar chrome from `RightSidebar` into a shared, edge-parameterized `SidebarShell` (`Edge::Left | Edge::Right`) covering layer-shell lifecycle, mirrored reveal & input region, rail + expandable sub-menu + viewport active-set derivation, collapsible/reorderable section blocks, slide-in sub-drawer host, bottom contextual rail actions, and the new unified top search + scope strip + cross-page hit list.
- `RightSidebar` and `LeftSidebar` become thin side-specific compositions registering their pages (`6` system pages on the right; `"settings"` on the left) and side-specific config keys/callbacks.
- Settings row rendering and editing are extracted into a pluggable `SettingsPage` backed by retained row nodes inside the shell's collapsible sections.
- **Trade-offs**: Higher upfront refactoring cost to separate `RightSidebar`'s chrome from its 6 pages, but permanently eliminates structural drift between left and right, gives LeftSidebar true multi-page extensibility out of the box, and keeps cross-page search/folding/drag-reorder single-sourced.

### Approach B — Parallel `LeftSidebar` Mirroring `RightSidebar` + Shared Small Helpers *(Rejected)*
Keep `RightSidebar` monolithic and add search directly inside it, while writing a second standalone `LeftSidebar` copying `RightSidebar`'s layout, reveal, rail, and section mechanics with only small shared helpers.
- **Trade-offs**: Lower short-term churn to `right_sidebar.cpp`, but duplicates ~1,000+ lines of rail/submenu/scroll-sync/reorder/search/focus state machine, guaranteeing future behavioral drift between left and right and contradicting the goal of identical implementation.

### Approach C — Restyle `PreferencesPage` Inside Full-Screen `Panel` *(Rejected)*
Keep Settings embedded inside `Panel` and visually imitate `RightSidebar` (collapsible sections, top-level "Settings" rail entry).
- **Trade-offs**: Fails the core requirement—Settings remains trapped inside the full-screen launcher surface, keeps grabbing full-screen pointer/keyboard input, cannot coexist with desktop interaction or `RightSidebar`, and shares zero architecture with the right sidebar.

---

## 5. Detailed Design

### 5.1 Mirrored Shell Geometry & Surface Lifecycle (`SidebarShell`)

Both sidebars instantiate the same `SidebarShell` configured by `SidebarConfig`:

| Property | `LeftSidebar` (`Edge::Left`) | `RightSidebar` (`Edge::Right`) |
|---|---|---|
| Layer-shell namespace | `"afloat-left-sidebar"` | `"afloat-notification-center"` *(unchanged)* |
| Anchor | `TOP \| BOTTOM \| LEFT` | `TOP \| BOTTOM \| RIGHT` |
| Layer & Exclusive zone | `OVERLAY`, `-1` | `OVERLAY`, `-1` |
| Top/Bottom margin | Bar height + margin (opposite side 0) | Bar height + margin (opposite side 0) |
| `kContentW` | `400px` | `400px` |
| `kRailExpandedW / kRailCollapsedW` | `170px / 70px` | `170px / 70px` |
| `innerReserveW` (unclipped escape) | `0px` (surface width `570px`) | `360px` (surface width `930px`, for notification fling) |
| Panel X at `p = 1` | Rail `[0, rw]`, Content `[rw, rw + 400]` | Content `[W - rw - 400, W - rw]`, Rail `[W - rw, W]` |
| Two-layer reveal (`p ∈ [0,1]`) | `railX = -rw * (1 - p)`<br>`contentX = rw - (2*rw + 400) * (1 - p)` | `railX = W - rw * p`<br>`contentX = (W - (400 + rw)) + (2*rw + 400) * (1 - p)` |
| Dynamic `wl_surface` input region | `[0, ceil(rw + 400)] × [0, H]` (`{}` when closing) | `[floor(W - rw - 400), W] × [0, H]` (`{}` when closing) |
| Collapse button icon | `chevron-left.svg` (expanded) / `chevron-right.svg` (collapsed) | `chevron-right.svg` (expanded) / `chevron-left.svg` (collapsed) |

- **Layer-shell inset hot-updates**: Because `LeftSidebar` hosts Settings (`bar.height`, `bar.position`, `bar.floating`) and may stay open alongside `RightSidebar` during live bar changes, `SidebarShell` exposes `setInsets(int top, int bottom)` (calling `zwlr_layer_surface_v1_set_margin` + `wl_surface_commit`), invoked from `main.cpp::reloadStandalone()` for every open sidebar—matching `Panel::setInsets(...)`.
- **Rail internal layout (both sides)** *(designer call)*: Both rails preserve left-to-right reading order—`4px` `TrailIndicator` at `x = 4`, `20px` icon at `25 + 10 * expProg`, `14px` title at `x = 70`, optional right-aligned badge (`11px SemiBold`). Only the panel position, slide direction, and bottom collapse chevron mirror between left and right.
- **Reveal timing**: `600ms Ease::OutQuint` on open, `600ms Ease::InQuad` on close (scaled by remaining travel on mid-flight reversal; instant snap under `reducedMotion()`).
- **Coexistence & narrow-screen arbitration** *(designer call)*:
  - `Controls` owns both `unique_ptr<RightSidebar>` and `unique_ptr<LeftSidebar>` (and routes `pointer`, `keyboard`, `tick`, `due`, `refresh`, `outputRemoved`, `dismiss`, `dismissForOverlay`).
  - Both sidebars may remain open simultaneously when `outputWidth >= (leftPanelMaxW + rightPanelMaxW)` (i.e. `>= 1140px`). On narrower outputs (`< 1140px`), opening one sidebar gracefully closes the opposite sidebar so the two panels never overlap.
  - Toast suppression checks the matching edge: right-edge toasts suppress when `RightSidebar` is open (or any sidebar showing notifications); left-edge toasts suppress when `LeftSidebar` is open.

### 5.2 Navigation Rail, Sub-Menus & Collapsible Sections

1. **Top-level pages & inline sub-menu**:
   - Identical to current `RightSidebar` (`.specs/sidebar-submenu-scroll-activation.md`):
     - Clicking an inactive top-level page switches pages with `600ms` stagger wave (`staggerEase`), resets scroll to `0`, closes any open sub-drawer, and expands that page's rail sub-menu (`240ms OutQuint`).
     - Re-clicking the already active top-level page toggles rail expansion (`170px ↔ 70px`, `300ms OutQuint`) and persists `leftSidebarExpanded` / `notificationCenterSidebarExpanded`.
   - Active sub-menu encoding is strictly two-dimensional:
     - **Left `4px` sub-mark height**: `10px` when that section is expanded anywhere on the page; `4px` dot when collapsed.
     - **Highlight (accent mark/icon + bold `ink` text)**: active **set** of every section that is both expanded AND currently intersecting the scroll viewport (multiple sub-items may highlight simultaneously).
   - Sub-item click semantics:
     - Collapsed → expand + smooth scroll to section + `ClickFlash` (`800ms OutQuint`) on section surface.
     - Expanded & not last-jumped → smooth scroll + `ClickFlash`.
     - Expanded & already last-jumped (`jumpedSectionKey == key`) → collapse section.
     - Notifications page exception preserved: `"all"` / `"sticky"` filter rows keep their filter toggle / re-click rail-toggle behavior.

2. **Collapsible full-bleed category sections**:
   - Shared `48px` header (`sectionHeaderH`) directly on full-bleed `look.section` block (`400px` wide), separated by `4px` `panelBg` gaps (`sectionGap`).
   - Header elements: `16px` category icon (`x = 16`, `accent` when expanded/dragging, `muted` when collapsed), `16px SemiBold` title (`x = 40`), optional right-aligned summary (`11px`, muted or accent), rotating `14px` `chevron-down.svg` (`160ms OutQuint`, `0 ↔ -90°`), and optional `2×3` drag grip dots.
   - Body drawer clips children and animates height (`240ms OutQuint`, instant under `reducedMotion()`). Collapsed drawer drops body hit regions.
   - **Drag-to-reorder**: supported both via section header grip and via rail sub-items, persisted per sidebar (`ui.sidebarSectionLayoutJson` for right, `ui.leftSidebarSectionLayoutJson` for left).
   - **Collapse state persistence** *(designer call)*: per-page collapsed section keys persist in `settings.json` (`ui.leftSidebarCollapsedSections`, `ui.rightSidebarCollapsedSections`, JSON object mapping `pageKey -> [collapsedSectionKeys]`, defaulting to all expanded) so user collapse choices survive closing/reopening the sidebar and shell restarts.

### 5.3 LeftSidebar — Pluggable `SettingsPage`

1. **Page registration**:
   - `LeftSidebar` registers page `0`: `{ key: "settings", title: "设置", icon: "icons/settings.svg" }`.
   - Sub-sections under `"settings"` use stable string keys (added as `"sectionKeys"` in `standalone_prefs.cpp` / `AppIndex::Preferences`):
     1. `"appearance"` — `外观` (`settings.svg`)
     2. `"bar"` — `顶部栏` (`podium.svg`)
     3. `"notifications"` — `通知` (`bell.svg`)
     4. `"controls"` — `操控` (`control-center.svg`)
     5. `"power"` — `电源` (`power.svg`)
     6. `"widgets"` — `组件` (`widget-add.svg`)
2. **Collapsible settings blocks & visual parity**:
   - Removes the legacy inactive-section dim overlay (`s.dim`). Every expanded settings category is immediately interactive; rail clicks use transient `ClickFlash` just like `RightSidebar`.
   - Section header optional right summary *(designer call)*: when a category contains modified (non-default) settings rows, displays `"N 项已改"` in `look.accent` (`11px`), and nothing when all rows are at default—providing at-a-glance customization visibility even while a category is collapsed.
   - Row content keeps exact settings geometry inside each section's body: `cardRadius = 6` (`choiceRadius = 5` for dropdowns), `28px + cardRadius` crescent revert-to-default button tucked behind the card right edge, inline choice dropdown expansion smoothly growing the owning section's body height, `SliderTick` + double-click knob reset, theme/preset 4-column swatch cards, and live wallpaper parallax preview card.
   - **Per-page section body inset**: `SidebarShell::beginSection` supports configurable body horizontal inset (default `x = 22px, w = 356px` for RightSidebar pages; `x = 8px, w = 384px` for `SettingsPage` so the `356px` row card + `28px` right-extending crescent revert button fit within `400px` with `8px` left/right margin and zero clipping).
3. **Retained-node section host contract**:
   - Unlike RightSidebar's 6 immediate-mode pages (which rebuild child nodes on `dirty`), `SettingsPage` mounts **persistent row subtrees** (`Row` nodes owning `Image` async wallpaper textures, `Input` + `EditorFeedback` carets, `Tween`s, `Pulse`s, and `SliderTick` state) inside each section's body so scrolling, hovering, live `reloadStandalone()` refreshes, and animations never reset active widgets or leak decoded textures.
   - Preserves `PreferencesPage`'s mid-gesture snapshot rebase guard (`gestureRevision` / `editRevision` / `changedAt`): live `preferencesChanged()` updates (e.g., async font discovery or live wallpaper reload) rebase unchanged rows in place without discarding an active text draft, slider drag, or open choice dropdown.
   - Collapsing a section cleanly dismisses any open choice dropdown inside it and ends any active inline text edit inside it before closing the drawer.
4. **Entry points & Launcher handoff**:
   - Top bar Settings button (`Control::Settings`), bar right-click `"壳层设置"`, and IPC (`settings toggle`, `native preferences`) toggle `Controls::openLeftSidebar("settings", -1, output)` instead of opening `Panel`.
   - In standalone `--shell`, activating a `pref:<rowIndex>` search match in `Panel` or pressing `Ctrl+,` inside `Panel` invokes `onOpenSettingsRow(rowIndex)` → closes `Panel` (`launch("close")`) and opens `LeftSidebar` on `"settings"`, expanding the target row's category, scrolling the row into view, and flashing the row with `ClickFlash`.
   - `onPreferencesOpened` (triggering async font catalog load + wallpaper palette previews), `onConfigChanged` (`reloadStandalone`), `onGeocodeCity`, live `preferencesChanged()` / `setLook()`, and `wallpaperChanged` preview refresh (`palettes->requestPreviews(...)`) wire directly through `Controls` / `main.cpp` for `LeftSidebar` without requiring `Panel` to be open or instantiated.
   - Legacy `--managed-launcher` / `--managed-shell` keeps its existing `Panel`-hosted `PreferencesPage` path gated by `index.managed`.

### 5.4 Unified Top Search Bar & Selectable-Scope Cross-Page Search

#### Visual Structure
```text
Unfocused & empty query (both sidebars):
┌────────────────────────────────────┐
│ 搜索全部…                       🔍 │  52px full-bleed look.railInk
└────────────────────────────────────┘

Focused or non-empty query on multi-page sidebar (pages.size() >= 2):
┌────────────────────────────────────┐
│ 蓝牙                            ×  │  52px full-bleed look.railInk
├────────────────────────────────────┤
│ 全部 4 │ 通知 1  音频 1  蓝牙 2    │  30px animated scope strip (240ms OutQuint)
└────────────────────────────────────┘
```

- **Search band (`52px`, `z = 4`, full-bleed `look.railInk`, `0px` radius)**:
  - **Persistent header subtree**: `searchBand` (owning the Noctalia `Input` + `EditorFeedback`) and `scopeBand` are persistent nodes mounted once on `SidebarShell` and never destroyed during immediate-mode body `rebuild(r)` passes, guaranteeing uninterrupted typing, caret motion, and IME preedit across live device/notification/scroll refreshes.
  - Frameless `Input` (`40px` tall, `13px` font, `EditorFeedback` caret, `text-input-v3` IME).
  - Right accessory: `15px` `search.svg` when empty; `24×24` hoverable `clearBg` + `12px` `close.svg` when non-empty.
  - Dynamic placeholder: `"搜索全部"` when scope is `All` on a multi-page sidebar; `"搜索<页面标题>"` when scope is a specific page (e.g. `"搜索设置"`, `"搜索通知"`, `"搜索网络"`).
- **Selectable scope strip (`0px ↔ 30px`, `240ms OutQuint`, `look.railInk`)**:
  - **Auto-hidden (`0px`)** when `pages.size() < 2` (so `LeftSidebar` stays a clean `52px` header until a 2nd page is added).
  - **Shown** on multi-page sidebars whenever `searchFocused || !query.empty() || scope != All`.
  - Contains `全部` + all registered pages (`通知 / 音频 / 网络 / 蓝牙 / 电池 / 日历`). On a `400px` wide bar, 7 compact chips fit on one row (`11px` label + optional `10px` mono hit count when `!query.empty()`); if future pages exceed `400px`, chips scroll horizontally smoothly.
  - Active scope chip uses `SemiBold` `ink` text + bottom `2px` `look.accent` bar animated via `launcher::Trail`; `0`-hit chips dim to `0.35` opacity during a query (unless currently selected).
  - Content scroll viewport adjusts smoothly from `H - 52` to `H - (52 + scopeH)` as `scopeBand` animates.

#### Scope & Search Behavior
1. **Default scope**:
   - Multi-page sidebar opens with `scope = All`.
   - Single-page sidebar opens with `scope = Page(0)`.
2. **Switching scope**:
   - Clicking `全部` sets `scope = All` (when `!query.empty()`, switches body to Cross-Page Grouped Hits view).
   - Clicking any specific page chip (e.g. `音频`) sets `scope = Page(idx)` AND switches the sidebar's active `pageIdx` to `idx` so rail selection, sub-menu, contextual bottom rail buttons, and body remain in complete sync; when `!query.empty()`, that page renders in **In-Place Live Filter** mode.
   - Clicking a rail nav item while typing switches to that page and sets `scope = Page(idx)` (keeping the query active for instant filtering); clicking a rail nav item with an empty query switches pages normally and resets scope to `All` (if unfocused).
   - Typing in the top search bar while a sub-drawer (`AudioRoute`, `NetworkProfile`, `BluetoothDetail`) is open automatically closes the sub-drawer so search results are immediately visible.
3. **Cross-Page Search Mode (`scope == All` && `!query.empty()`)**:
   - Queries every registered page's search provider (case-insensitive folded substring matching `fold(...)`, supporting Chinese + English + aliases).
   - Lazy audio initialization *(designer call)*: if `RightSidebar` runs a cross-page search before `host.audio` has been lazily created, initialize `host.audio` immediately so audio devices/streams are searchable from any starting page.
   - Renders collapsible full-bleed `sectionBg` groups ordered by page index, omitting pages with `0` hits:
     - **Group header (`48px`)**: page icon (`16px`, `accent`), page title (`16px SemiBold`), hit count (`"N 项"`, `11px muted`), clickable `"前往 →"` chip (switches scope to that page keeping the query for full in-place interaction), and collapse chevron.
     - **Hit cards (`cardBg`, `6px` radius, `46–54px` tall)**: left `16px` icon, primary title (`13px SemiBold`), secondary subtitle (`11px muted`: sub-section name + context/snippet), right-aligned live state text (`已连接`, `80%`, `已开启`, timestamp, etc.). Supports hover veil, `0.985` press scale, `ClickFlash`, and keyboard `Up/Down/Enter` navigation.
     - **Clicking a hit**: clears search, switches to that page, expands the hit's target sub-section so the user sees it in full context, scrolls the target section/item into view, and triggers `ClickFlash`. For Calendar event hits on another date, also sets `selectedDate` / `viewYear` / `viewMonth` to the matched event's date before scrolling to `"agenda"`.
   - **Rail & scroll while in Cross-Page Mode**: changing query or scope resets scroll to `0`. While viewing cross-page hits (`scope == All`), the rail skips normal single-page `recomputeViewportSections` against the hit list so active-set marks do not flicker against synthetic groups; clicking any rail page jumps directly to that page with the current query active as a single-page filter.
   - **Empty state**: centered `"无匹配项"` (`15px ink`) + `"尝试其他关键词或切换范围"` (`12px muted`).
4. **Single-Page In-Place Filter Mode (`scope == Page(idx)` && `!query.empty()`)**:
   - **Temporary expand without clobbering saved collapse state**: any collapsed section with `≥ 1` matching item temporarily expands for the duration of the query; sections with `0` matches hide completely. Clearing the query restores every section's pre-search user collapse state.
   - **Top hero cards outside sections** *(designer call)*: during single-page search, decorative status hero banners (Network status summary card, Battery charge % hero) hide so matched sections/controls appear immediately at the top; interactive top controls outside sections (Bluetooth master `"蓝牙"` & `"允许被附近设备发现"` toggles) participate in matching and render only when matched.
   - **Per-page matching rules**:
     - **Settings**: matches section title (shows entire section) or row `title`, `key`, `keywords`, option `labels`, `cards` labels.
     - **Notifications**: searches all history (`appName`, `summary`, `body`) regardless of `stickyOnly` (tagging sticky hits cleanly), rendering real interactive notification cards.
     - **Audio**: matches section title or output/input device `title`/`name`, hardware port `description`/`name`, stream `title`/`mediaName`, sound card `description`/`profile`, plus fixed controls (`音量`/`静音`/`audio`/`volume`).
     - **Network**: matches section title or Wi-Fi `ssid`, wired profile `name`, VPN/saved profile `name`/`kind`, plus fixed controls (`Wi-Fi`/`隐藏网络`/`有线`/`VPN`).
     - **Bluetooth**: matches section title or paired/nearby device `alias`/`name`/`address`, plus fixed controls (`蓝牙`/`发现`).
     - **Battery**: matches section title or control labels/keywords (`电池健康`/`电量历史`/`电源模式`/`省电`/`均衡`/`性能`/`界面节能`/`减弱动效`/`关闭光晕`/`关闭频谱`/`充电保护`/`固件限充`/`定时允许充满`/`合盖保持运行`).
     - **Calendar**: matches section title or agenda events (`title`/`date`/`time` across stored events, not only today), world clock city/timezone labels, TickTick subscription URLs/labels, plus fixed controls (`月历`/`日程`/`时钟`/`滴答清单`).

### 5.5 Focus Ownership, Keyboard Routing & IME

- **Per-surface keyboard focus routing**:
  - `main.cpp`'s `wayland.setKeyboardFocusCallback` notifies `Controls` whenever keyboard focus enters/leaves `leftSidebar`, `rightSidebar`, or `flyout` (storing the currently keyboard-focused surface pointer).
  - `Controls::keyboard` routes key events strictly to the focused surface (falling back only if exactly one surface is open), preventing simultaneous LeftSidebar + RightSidebar from fighting over keystrokes.
- **Single-editor ownership per sidebar (unifying `InputDispatcher` + legacy manual `TextInputClient`)**:
  - `SidebarShell` owns one Noctalia `InputDispatcher` bound to `m_surface` and `m_connection.textInputService()`, serving both the persistent `TopSearch` `Input` and `SettingsPage`'s persistent `row.field` `Input`s.
  - RightSidebar's existing inline fields (`WifiPassword`, `HiddenSsid`, `ProfileAddresses`, `BtAlias`, `EventTitle`, `TickTickUrl`, `ChargeStart/End`) either migrate onto Noctalia `Input` or stay on their direct `TextInputClient` behind `SidebarShell`'s single `ActiveEditor` arbiter (`None` / `TopSearch` / `SettingsField` / `LegacyPageField`).
  - Whenever `ActiveEditor` changes, the outgoing owner MUST explicitly release first (`dispatch.setFocus(nullptr)` for dispatcher-owned `Input`s, or `ime->clearFocusedClient(...)` + preedit reset for legacy fields) before the incoming owner binds—guaranteeing zero overlapping `text-input-v3` focus on the same `wl_surface`.
  - Transitioning to any active editor sets `KEYBOARD_INTERACTIVITY_EXCLUSIVE` + `wl_surface_commit`; transitioning to `None` clears IME focus and reverts to `KEYBOARD_INTERACTIVITY_ON_DEMAND` + `wl_surface_commit`.
  - Closing the sidebar sets `KEYBOARD_INTERACTIVITY_NONE` + `wl_surface_commit`, releases all editor/IME focus, and calls `m_connection.stopKeyRepeat()`.
- **Unified keyboard shortcuts (when sidebar has focus)**:
  - `Ctrl+F` or `/` (when `ActiveEditor == None`): focus `TopSearch` and reveal scope strip (if multi-page).
  - `Ctrl+1..9`: on multi-page sidebars switches top-level page; on single-page sidebars (`LeftSidebar` today) jumps to sub-section `1..N` (preserving legacy `Ctrl+1..6` settings muscle memory).
  - `Up` / `Down` + `Enter`: navigates cross-page search hits when in `All` search view, navigates settings rows/dropdown options in Settings, or switches pages when unfocused on RightSidebar (preserving existing behavior).
  - **`Escape` cascade** *(designer call)*:
    1. Active IME preedit → consumed by IME.
    2. `ActiveEditor == PageField` → exit inline edit (revert/cancel), return to `ON_DEMAND`.
    3. Open Settings choice dropdown → dismiss dropdown.
    4. Open sub-drawer (or pending delete confirm) → cancel confirm / close sub-drawer.
    5. `!query.empty()` → clear query & restore section collapse states (keep `TopSearch` unfocused or focused? Unfocus `TopSearch` and revert to `ON_DEMAND` if user was not typing, or clear text first and second `Esc` blurs `TopSearch` → **clear text on 1st `Esc`, blur `TopSearch` & collapse scope strip on 2nd `Esc`, close sidebar on 3rd `Esc`**).
    6. `ActiveEditor == TopSearch` (empty query) → blur `TopSearch`, collapse scope strip, reset scope to `All`, revert to `ON_DEMAND`.
    7. Otherwise → close sidebar.

---

## 6. Module Boundaries & What's Left to the Builder

### High-Level Module Split
- `native/sidebar_shell.{h,cpp}` — Shared `SidebarShell` (`Surface` + `TextInputClient`), `SidebarConfig`, `SidebarPage` interface, mirrored rail + sub-menu + `TrailIndicator`, collapsible/reorderable section host, top `52px` search + `30px` scope strip, cross-page hit list, scroll & rubber-band/overscroll physics, keyboard/IME focus arbiter.
- `native/right_sidebar.{h,cpp}` & `native/right_sidebar_pages.cpp` — Right sidebar composition (`Edge::Right`), the 6 system pages, their search providers & in-place filter hooks, notification fling layer, and horizontal sub-drawers.
- `native/left_sidebar.{h,cpp}` — Left sidebar composition (`Edge::Left`), registering `SettingsPage` and side-specific callbacks/persistence.
- `native/settings_page.{h,cpp}` & `native/preferences.{h,cpp}` — Retained-node `SettingsPage` implementing `SidebarPage` (reusing or moving the row mount/draw/edit/commit logic from `preferences.cpp`, while preserving legacy `PreferencesPage` for `--managed-*` rollback).
- `native/standalone_prefs.cpp` & `native/apps.h` — Add stable `sectionKeys` alongside `sections` and `icons`.
- `native/controls.{h,cpp}`, `native/panel.{h,cpp}`, `native/main.cpp`, `native/meson.build` — Dual sidebar ownership in `Controls`, per-surface keyboard focus routing, standalone launcher → `LeftSidebar` handoff, and build target updates.

### Left to the Builder
- Exact C++ class/struct signatures of `SidebarPage`, `SearchHit`, `SectionBuild`, and how `SettingsPage` shares or moves code from `preferences.cpp` without code duplication.
- Scroll physics implementation details (unified edge overscroll / scrollbar thumb layout shared between immediate and retained pages).
- Exact visual spacing/padding micro-tuning inside cross-page hit cards and `30px` scope chips within `lazer-ui-style` tokens.
- Verification harness & isolated Niri test scripts (`scripts/isolated-session.sh`, `scripts/isolated-niri-run.sh`) covering dark/light themes, fractional scaling, coexistence, collapsible persistence, IME focus handoff, and cross-page/single-page search.

---

## 7. Summary of Designer Calls (For User Review)

The following defaults were settled to keep behavior coherent and can be adjusted before planning:
1. **Rail reading direction**: Both left and right rails keep LTR internal alignment (`4px` mark at `x = 4`, icon, label, badge); only panel anchoring, slide direction, and collapse chevron mirror.
2. **Coexistence threshold**: Both sidebars can stay open together on displays `>= 1140px` wide; on narrower screens, opening one closes the other.
3. **Collapse persistence**: Collapsed section states persist per sidebar in `settings.json` (`ui.leftSidebarCollapsedSections`, `ui.rightSidebarCollapsedSections`); search temporarily expands matched sections and restores persisted state on clear.
4. **Settings section header summary**: Shows `"N 项已改"` in `accent` when a category has non-default rows (blank when all default).
5. **Lazy audio on cross-page search**: First cross-page search in RightSidebar initializes `host.audio` if not yet created so audio items are never silently omitted.
6. **Clicking a cross-page hit**: Clears search, switches to that page, expands the target sub-section (and switches Calendar `selectedDate` for non-today event hits), scrolls into view, and fires `ClickFlash`; clicking a group's `"前往 →"` keeps the query and narrows scope to that page for in-place interaction.
7. **Hero cards during single-page search**: Pure status hero banners (Network/Battery top summary cards) hide during active single-page search so matched controls surface immediately; interactive top toggles (Bluetooth master/discoverable) participate in filtering.
8. **`Escape` cascade**: IME preedit → inline field → dropdown → sub-drawer → clear search text → blur search & hide scope strip → close sidebar.
