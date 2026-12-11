# Linked-disable reasons in the settings panel

## Existing patterns (authority)
- `LazerSettingsRow.footerText`: visible reason under a greyed row
  (lockClockRow: clock-placement hint). Renders only for inline/standard
  presentations; split (slider) and choice rows reserve no footer space.
- `PresetSchemePicker`: muted blocked line under the title
  ("关闭「壁纸主题色」后生效") + grid dimmed to 0.55 while inactive.

## Audit of linked disables (visible reason today?)
| Row | Gate | Reason today |
|---|---|---|
| lockClockRow | clockPlacementAvailable | footerText hint — OK |
| autoModeRow | scheme == auto | none |
| sunrise/sunset rows | auto + follow-time | none (location timetable only in searchable description) |
| cityRow | auto + follow-location | footer only for geocode errors |
| latitude/longitude rows | auto + follow-location | none |
| blurSurfaceOpacityRow | enableBlur | none |
| overviewSolidRow | overviewBackground | none |
| overviewBlurRow | overviewBackground && !solid | none |
| overviewTintRow | overviewBackground | none |
| screenCornerRadiusRow | screenRoundedCorners | none |
| ThemeSchemePicker | themeAdaptation on | none (inverse of preset picker) |
| PresetSchemePicker | themeAdaptation off | blocked line — OK |
| bar.floatingMarginRow | floating | none |
| sidebar custom charge-limit slider | smart limit on | none (just greyed) |

## Plan
- Extend LazerSettingsRow footer reservation/positioning to split and choice
  presentations (only rows that set footerText grow; others unchanged).
- Add footerText reasons to the rows above; mirror preset picker in
  ThemeSchemePicker (blocked line + dimmed grid).
- AC-01 Footer renders inside the card for split/choice rows when set.
- AC-02 Every audited row shows its blocking reason while disabled, and
  nothing extra while enabled.
- AC-03 Shell restarts clean; check-shell.sh passes.
