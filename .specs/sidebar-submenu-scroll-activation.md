# Sidebar sub-menu scroll activation

## Goal
Rail submenu activation follows the content page: the topmost section
intersecting the viewport becomes active when expanded; clicking a sub
jumps to its section and highlights it in the page; clicking the active
sub again collapses that section block and clears activation.

## Locked decisions
- Active section = first section (layout order) intersecting the viewport,
  active only if expanded; if that section is collapsed, nothing is active.
  Exception: a clicked section is sticky-active while expanded and visible
  (jump targets near the page end cannot scroll to the viewport top);
  stickiness ends on collapse or on leaving the viewport; the 1.2s timer
  only abandons a jump that never became visible.
- Page block highlight is NOT persistent activation: it is the shared
  ClickFlash wash after a rail click jump only (`flashSection`).
- `activateSection` evaluates the viewport immediately (stickySeen), so
  targets on pages that fit the viewport without scrolling still land.
- `SidebarSectionHost` owns derivation: auto-detects its Flickable ancestor,
  recomputes on contentY / height / expanded / visible changes, exposes
  `activeSectionKey`, signal `activeSectionChanged(string key)`, and
  `collapseSection(key)`. It also sets `highlighted` on section items.
- `SidebarCollapsibleSection` gains `highlighted` (default false): accent
  border on the section surface while highlighted.
- Each SystemSidebar page exposes `property alias sectionHost: sectionHost`
  and `collapseSection(key)` delegating to the host. Battery: history/power
  sections move inside `sectionHost` (currently siblings in mainCol, so
  host APIs cannot reach them).
- Panel: per-page Connections accept host reports only for the current
  page; `selectPage` syncs `activeSubKey` from the new page's host (system
  pages). `jumpToSection`: notifications active re-click toggles rail,
  otherwise sets filter; system active re-click collapses section and
  clears `activeSubKey`; otherwise sets `activeSubKey` and scrolls.
- Rail: sub click always emits `sectionSelected` (toggle arbitration moves
  to Panel); `activeSubIndex` no longer falls back to first sub.
  Main-icon re-click rail toggle unchanged.

## Acceptance criteria
- AC-01 Scrolling a system page moves rail activation to the topmost
  visible expanded section; none active when it is collapsed.
- AC-02 Clicking an inactive sub scrolls to its section, expands it, marks
  it active in rail, and highlights its block in the page (accent border).
- AC-03 Clicking the active sub collapses its block and clears activation
  (no rail sub active, no page highlight).
- AC-04 Collapsing a section via its page header also clears/moves
  activation per the same derivation rule.
- AC-05 Switching main page syncs activation from the new page's viewport;
  notifications filter behaviour unchanged (active re-click toggles rail).
- AC-06 Battery history/power reachable by host APIs (expand/collapse/
  scroll/highlight) like other sections.
- AC-07 No QML errors in isolated probe mounting the sidebar + one page;
  `scripts/check-shell.sh` clean apart from pre-existing calendar JSON.
