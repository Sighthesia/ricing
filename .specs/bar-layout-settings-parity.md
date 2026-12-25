# Bar Layout Sorting & Widget Settings Menu Parity Spec

Target: Migrate Quickshell's bar layout editing (layout mode + drag-to-reorder + add/remove/move) and paged right-click widget settings menu into Afloat Native (`native/`, C++23 / Noctalia v5.7.0).

Authoritative Quickshell references:
- `services/BarLayoutService.qml`, `services/barlayout/{BarLayoutLayoutModel,BarLayoutDrag}.js`
- `services/WidgetSettingsRegistry.js`, `modules/bar/widgets/ContextSettings.js`
- `modules/bar/{BarContent,BarContextPopupActions,ContextMenuRow}.qml`
- `modules/bar/{ContextMenuLogic,ShippedWidgets,WidgetIcons}.js`
- `modules/lazerbar/{LazerSettingsRow,LazerSettingsChoice,LazerSettingsSwatch}.qml`
- `services/i18n/Strings.js`

## Hard Constraints
- Do not touch concurrent user modifications: `native/preferences.cpp`, `native/right_sidebar.cpp`, `native/right_sidebar_impl.h`, `native/right_sidebar_pages.cpp`, `native/style.h`.
- Preserve unknown keys, entry order, disabled entries, and backups via `ConfigStore::update` (`layout.json` and `settings.json`).
- Keep `layout.json` compatible with Quickshell rollback (exact `../../modules/bar/widgets/*.qml` `source`, `version: 1`, `<id>:<index>` `instanceKey`).
- Resolve targets by `instanceKey` (fallback `(section, index)` only when `instanceKey` is empty) so disabled/unsupported/`system-monitor` entries never shift indices.
- `widget-settings` inline controls update live values in place without rebuilding row nodes or dropping slider drag.
- Respect `lazer::reducedMotion()` across all slide, opacity, hover, indicator, revert, and `lazer::Pulse` animations.
- Single-clock page transitions in context menu (`slowMs = 240ms`, `Ease::OutCubic`, no competing host height tween).
- Omit `system-monitor` from the add-widget catalog (not shipped in `ShippedWidgets.js` and not rendered in `native/bar.cpp`).
- Keep `afloat-native-lock` build clean (`meson.build`).

## Acceptance Criteria
- `AC-01`: `native/widget_settings.{h,cpp}` mirrors the 14 shipped catalog widgets (`clock`, `tray`, `active-window`, `workspaces`, `brightness`, `volume`, `bluetooth`, `network`, `media`, `notifications`, `settings`, `launcher`, `divider`, `battery`), icons, Chinese labels, default QML source paths, all 10 `WidgetSettingsRegistry` definitions, inline controls (`network.showTraffic`, `volume.deviceReadout`, `brightness.levelReadout`, `divider.{color,opacity}`), and `divider` swatch palette (`default`/`white`/`muted`/`pink`/`green`).
- `AC-02`: `native/layout_edit.{h,cpp}` supports `ensureWidgetsModel` (seeds default or migrates legacy arrays), `move-left`, `move-right`, `move-section`, `remove` by `instanceKey` (with `(section, index)` fallback), `applyMoveWidget(instanceKey, section, index)`, `applyAddWidget(widgetId, section)`, `applyRemoveWidget(instanceKey)`, and `settings.json` helpers (`seedWidgetInstanceDefaults`, `applyWidgetInstanceSetting`, `removeWidgetInstanceSettings`).
- `AC-03`: `BarSettings` preserves per-slot `instanceKeys`, `dividerAlphas`, `dividerColors`, and `instanceStyles` map keyed by `instanceKey`, resolves `network`/`volume`/`brightness`/`battery`/`media` from live instance keys (fallback `:0` → `widgetSettings.<id>` → defaults), and `BarHost::{applyStandalone,reconfigure}` detect changes to `dividerAlphas`, `dividerColors`, `instanceKeys`, and `instanceStyles`.
- `AC-04`: `BarScene` renders per-slot `divider` color + opacity and per-instance `network`/`volume`/`brightness`/`battery`/`media` settings; in `layoutMode`, lifts width caps/overflow, keeps bars revealed, draws dockzone outlines (`left`/`center`/`right`, 1px border, `fast 100ms`), dims dragged widget to `0.3`, draws `3px` rounded green drop caret using `BarLayoutDrag.js` math, supports left-drag reorder across and within sections (including dropping into empty sections), cancels on `Leave`, and right-clicking blank space passes the hit/nearest `section` (`0`/`1`/`2`).
- `AC-05`: `Flyout::contextPanel` implements the 260px paged right-click menu (`""` root with 3 card blocks and no divider lines, `"move"`, `"add-widget"` 2-column grid staying open on pick, `"widget-settings"` with `toggle`, `choice`, `swatch`, `slider`, and crescent revert button), single `240ms OutCubic` slide/header/clip clock, dimmed disabled `小组件设置` when `!hasSettings`, routing `hasSettings && !hasInlineControls` to `onOpenPreferences()`, and in-place value sync during slider drags / live refreshes.
- `AC-06`: `meson compile -C <stage>/build` compiles cleanly with zero new warnings; `afloat-native` and `afloat-native-lock` link cleanly.
- `AC-07`: Isolated Niri/Xvfb verification exercises and visually captures: (1) paged root menu with 3 blocks, (2) entering layout mode with dockzone outlines, dragging a widget to reorder within/across sections with live drop caret and persisted `layout.json`, (3) opening `add-widget` 2-col grid and adding a `divider`, (4) opening `divider` inline `widget-settings` (swatch + opacity slider + crescent revert button) and verifying live bar divider color/opacity update and persisted `settings.json`, (5) removing the added divider and verifying `layout.json` and `settings.json` cleanup, and (6) `network` toggle or `volume` choice inline control.
