# Sidebar sub-menu scroll activation

## Goal
Rail submenu activation mirrors the content page as a SET: every section
that is expanded AND intersects the viewport is shown active in the rail
sub-menu at the same time (e.g. calendar + agenda together). Clicking a
sub jumps to its section (expanded + temporary ClickFlash in the page);
clicking an already-active sub collapses that section block, which
removes it from the active set.

## Locked decisions
- Active set = all sections (layout order) that are visible, expanded, and
  intersect the Flickable viewport. No single-active, no topmost rule, no
  sticky clicked state: membership is purely derived on every recompute
  (contentY / height / expanded / visible changes).
- Rail encoding is two-dimensional: the left sub mark's LENGTH shows
  expanded state (long = expanded anywhere, 4px short dot = collapsed),
  while highlight (accent mark/icon, bold primary text) shows only
  in-viewport membership. The host also derives `expandedSectionKeys`
  (visible + expanded, regardless of viewport) for the mark length.
- `SidebarSectionHost` owns derivation: auto-detects its Flickable ancestor,
  exposes `activeSectionKeys` (var array of strings) and signal
  `activeSectionsChanged(var keys)`, plus `collapseSection(key)`,
  `expandSection(key)`, `flashSection(key)`.
- Page block highlight is temporary only: the shared ClickFlash wash after
  a rail click jump (`flashSection` on the section). No persistent fill,
  no border.
- Each SystemSidebar page exposes `property alias sectionHost: sectionHost`
  and `collapseSection(key)` delegating to the host.
- Panel holds `activeSubKeys` (var array). Per-page Connections accept host
  reports only for the current page; `selectPage` syncs `activeSubKeys`
  from the new page's host (system pages). `jumpToSection` click semantics
  by section state: collapsed -> jump + expand + flash; expanded but not
  yet jumped-to (`jumpedKey` differs) -> jump + flash only; expanded and
  already the jumped-to section -> collapse (derivation then drops it from
  the set). The host tracks `jumpedKey` (cleared on collapse, on leaving
  the viewport after landing, or after the jump grace timer if it never
  landed). Notifications: active re-click toggles rail, else sets filter.
- Rail: property `activeSubKeys` (var). A sub row is active iff its key is
  in the set (and its page is selected/open). Notifications page receives
  `[filter]` from the panel binding. Sub click always emits
  `sectionSelected`; arbitration lives in the panel. Main-icon re-click
  rail toggle unchanged.

## Acceptance criteria
- AC-01 With several expanded sections in the viewport, ALL of them are
  active in the rail sub-menu simultaneously; collapsed or off-screen
  sections are not highlighted. Off-screen expanded sections still show
  the long (non-accent) left mark; collapsed sections show the short dot.
- AC-02 Scrolling moves sections in/out of the active set as they enter/
  leave the viewport or expand/collapse.
- AC-03 Clicking a collapsed sub jumps to it, expands it, flashes its
  block (ClickFlash), and it joins the active set. Clicking an expanded
  sub that has not been jumped to yet only jumps (+flash).
- AC-04 Clicking the jumped-to expanded sub a second time collapses its
  block; it leaves the active set (others remain). Clicking it again then
  jumps + expands anew.
- AC-05 Switching main page syncs the set from the new page's viewport;
  notifications filter behaviour unchanged (active re-click toggles rail).
- AC-06 Battery history/power reachable by host APIs like other sections.
- AC-07 No QML errors in isolated probe mounting the full panel;
  `scripts/check-shell.sh` clean apart from pre-existing calendar JSON.
