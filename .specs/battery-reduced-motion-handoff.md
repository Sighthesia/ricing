# Handoff: Battery-Aware Reduced Motion & Visual Power-Saving Mode

## Background & Goal
This ThinkBook (Ryzen 7 6800H, `processor.max_cstate=2` required by hardware stability) needs lower GPU/compositor power draw when running on battery.
`afloat` already gates its animations behind `MotionTokens.reducedMotion` (verified by `scripts/check-motion.py`), and `BatteryService.onAcPower` already tracks AC vs. battery state via `UPower`. However, `MotionTokens.reducedMotionOverride` is currently hardcoded to `false` and not wired to `SettingsService` or `BatteryService`.

Target behavior:
1. Allow users to disable animations (`reducedMotion`) manually or automatically when on battery.
2. Optionally tie heavy shader/visual effects (`enableBlur`, `ripplePulseEnabled`, `flashGlowEnabled` in `SettingsService.appearance`) to a battery visual power-saving mode, without overwriting the user's AC-mode preferences.

## Existing Infrastructure (Verified in Repo)
- **`modules/lazerbar/MotionTokens.qml`** (singleton):
  - `property bool reducedMotionOverride: false`
  - `readonly property bool reducedMotion: reducedMotionOverride`
  - Note: Check if `modules/lazerbar/qmldir` vs `modules/bar/` imports the same `MotionTokens` singleton (`LazerBar.MotionTokens` / `Lazer.MotionTokens` in `shell.qml`). Keep one single source of truth.
- **`services/SettingsService.qml`** (singleton):
  - `appearanceDefaults` already includes `enableBlur`, `ripplePulseEnabled`, `flashGlowEnabled`.
  - `powerDefaults` holds device power policy (edited from the battery popup).
- **`services/BatteryService.qml`** (singleton):
  - `readonly property bool onAcPower: root.ready && !UPower.onBattery`
- **`scripts/check-shell.sh`**: Default verification gate (`qs -c afloat` live log).
- **`scripts/check-motion.py`**: Static gate ensuring animations gate on `MotionTokens.reducedMotion`.

## Scope & Requirements
1. **Settings Schema (`services/SettingsService.qml`)**:
   - Add a `reducedMotionMode` setting (e.g. `"off" | "auto" | "on"`, default `"off"` or `"auto"` per user preference; `"auto"` means enabled when `!BatteryService.onAcPower`) — or `power.reduceMotionOnBattery` + `appearance.reducedMotion`.
   - Add an optional `power.reduceEffectsOnBattery` toggle (default `false` or `true` — decide cleanly) to also suppress blur/ripple/glow (`enableBlur`, `ripplePulseEnabled`, `flashGlowEnabled`) while on battery without mutating persisted AC values (compute effective values or bind in consumers / `LazerTheme` / `MotionTokens`).
2. **Wiring (`MotionTokens.qml` / `shell.qml`)**:
   - Bind `MotionTokens.reducedMotion` (or `reducedMotionOverride` + effective binding) to the resolved policy (`manual on` || (`auto` && `!BatteryService.onAcPower`)).
   - Ensure switching AC <-> Battery updates `MotionTokens.reducedMotion` live with zero restart required.
   - Ensure any continuously running visual timers/shaders (e.g. `DockzoneSpectrum`, click/entry flashes, wave transitions) respect `MotionTokens.reducedMotion` and stop running frames when disabled.
3. **UI & IPC Control**:
   - Expose the toggle in the Settings panel (Appearance or Battery/Power popup) following existing `SettingsService` patterns.
   - Optionally expose an IPC handler via `afloat-ipc` (e.g. `shell` or `settings` target) if external power scripts (`/usr/libexec/apu-ac-cap.sh`) want to trigger or query it.

## Constraints (from `AGENTS.md`)
- **Do not write or run automated tests**; verify via live shell (`scripts/check-shell.sh`) and `scripts/check-motion.py`.
- All IPC commands must target `-c afloat`.
- Do not add a second inline `component` in QML files that already have one; register separate QML files in `qmldir` if needed.
- Avoid animating `Loader` width/height or breaking existing `reducedMotion` contracts documented in `docs/superpowers/specs/`.

## Acceptance Criteria (`AC-xx`)
- **AC-01**: `SettingsService` persists the reduced-motion policy (`off` / `auto` / `on`) across restarts.
- **AC-02**: When set to `auto` and `BatteryService.onAcPower === false`, `MotionTokens.reducedMotion` evaluates to `true` immediately; plugging AC restores `false`.
- **AC-03**: Settings UI allows switching the policy without QML warnings/errors.
- **AC-04**: `scripts/check-shell.sh` passes cleanly (exit 0) after live toggle and AC/battery transition, and `scripts/check-motion.py` reports no regressions.
