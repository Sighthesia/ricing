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
  from the new page's host (system pages). `jumpToSection`: notifications
  active re-click toggles rail, otherwise sets filter; system page: if the
  clicked key is in `activeSubKeys`, collapse that section (derivation
  then drops it from the set); otherwise scroll to it (expand + jump) and
  flash it. The panel never forces the set; the host derivation owns it.
- Rail: property `activeSubKeys` (var). A sub row is active iff its key is
  in the set (and its page is selected/open). Notifications page receives
  `[filter]` from the panel binding. Sub click always emits
  `sectionSelected`; arbitration lives in the panel. Main-icon re-click
  rail toggle unchanged.

## Acceptance criteria
- AC-01 With several expanded sections in the viewport, ALL of them are
  active in the rail sub-menu simultaneously; collapsed or off-screen
  sections are not.
- AC-02 Scrolling moves sections in/out of the active set as they enter/
  leave the viewport or expand/collapse.
- AC-03 Clicking an inactive sub scrolls to its section, expands it, flashes
  its block (ClickFlash), and it joins the active set.
- AC-04 Clicking an active sub collapses its block; it leaves the active
  set (others remain).
- AC-05 Switching main page syncs the set from the new page's viewport;
  notifications filter behaviour unchanged (active re-click toggles rail).
- AC-06 Battery history/power reachable by host APIs like other sections.
- AC-07 No QML errors in isolated probe mounting the full panel;
  `scripts/check-shell.sh` clean apart from pre-existing calendar JSON.
