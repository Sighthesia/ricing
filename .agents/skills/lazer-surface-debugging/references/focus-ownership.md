# Multi-Instance Focus Ownership & Wayland IME

Diagnose and prevent keyboard-focus bugs where a surface or editable `Input` works on first open, then drops typing on second open, after page switching, or after an IME composition handoff.

## Core Pattern

Keyboard input in Afloat Native travels through three gates:
1. **Compositor keyboard interactivity**: `zwlr_layer_surface_v1_set_keyboard_interactivity(role, mode)` (`EXCLUSIVE`, `ON_DEMAND`, or `NONE`) + `wl_surface_commit(m_surface)`.
2. **Noctalia `InputDispatcher` focus**: `dispatch.setFocus(targetInputArea)` / `dispatch.setFocus(nullptr)` bound to the surface's `TextInputService` via `dispatch.setTextInputContext(m_surface, &ime, true)`.
3. **Single active owner**: exactly one editable `Input` (e.g., `Panel`'s `editor` in `native/panel.cpp`, or `PreferencesPage`'s `search` vs active inline row `field` in `native/preferences.cpp`) may hold focus per state.

Bugs occur when multiple mounted `Input` instances self-elect, when a closing surface leaves stale focus or key-repeat active, or when `text-input-v3` preedit state leaks across an overlay handoff.

## Checklist

| Check | What to inspect |
|---|---|
| Compositor interactivity | Does `setOpen(true)` / `setPin(true)` set `EXCLUSIVE` (or `ON_DEMAND` for `right_sidebar.cpp`) and `wl_surface_commit`, and does close reset to `NONE` + `m_connection.stopKeyRepeat()`? |
| Live editable instances | Count every mounted `Input` across launcher (`editor`), embedded preferences (`search`, `rows[i].field`), and standalone overlays. |
| Single ownership rule | Which state boolean (`inPreferences`, `writing >= 0`, `preview.focused()`, `open`) uniquely picks the one allowed owner? |
| Centralized assignment | Are all focus transitions routed through one lifecycle entrypoint (`Panel::setOpen`, `Scene::showPreferences`, `Scene::resumeLauncher`, `PreferencesPage` edit start/commit)? |
| Explicit release | Does the outgoing owner call `dispatch.setFocus(nullptr)` (and `row.caret->reset()` for inline editors) before yielding? |
| IME / `text-input-v3` reset | Does focus handoff clear or notify `TextInputService` (`ime.notifyClientStateChanged`, `noctalia-input.patch`) so abandoned preedit never replays as an `Escape` or stale commit on the new target? |

## Native Focus & IME Traps

### 1. Second-open focus loss (`native/panel.cpp`, `native/preferences.cpp`)
- `Panel` hosts both the launcher (`editor`) and in-surface `PreferencesPage` (`search` + row `field`s).
- Entering preferences (`Scene::showPreferences`) must release launcher focus (`dispatch.setFocus(nullptr)`) so the launcher `editor` cannot fight `PreferencesPage`'s `InputDispatcher`.
- Returning to the launcher (`Scene::resumeLauncher`) or reopening (`Panel::setOpen(true)`) must deterministically reassign `dispatch.setFocus(editor->inputArea())` and reset stale close-time state (`returnState`, `inPreferences`, `writing`).
- When a preview pane (`preview.focused()`) or modal overlay intercepts keys, defer back to `editor->inputArea()` cleanly once text entry resumes instead of letting both wrapper and editor compete.

### 2. External caret & `text-input-v3` preedit replay (`noctalia-input.patch`)
- Editors using Afloat's animated caret call `Input::useExternalCaret(selectionColor)` (`native/noctalia-input.patch`), which hides Noctalia's blinking caret while keeping native cursor stops, horizontal scroll, and `text-input-v3` IME cursor-rect updates intact.
- During active composition (`editor->composing()`), notify `ime.notifyClientStateChanged(editor, TextInputChangeCause::Other)` as layout/caret updates (`native/panel.cpp`).
- When handing keyboard focus between an overlay and a text field (or closing a surface mid-composition), clear `dispatch.setFocus(nullptr)` and reset IME state so abandoned preedit does not replay into the next surface as an unexpected `Escape` or text commit. (See `native-platform-traps` for patch details.)

## Anti-Pattern vs. Best Practice

| Avoid | Do instead |
|---|---|
| Let multiple mounted `Input` widgets call `setFocus` from scattered callbacks | Derive one ownership predicate from `open` + active view (`inPreferences`, `writing`) and assign focus in one outer transition function |
| Hide a view visually while leaving its `InputArea` focused | Call `dispatch.setFocus(nullptr)` and reset inline carets (`row.caret->reset()`) on deactivate/close |
| Forget `wl_surface_commit` after changing `keyboard_interactivity` | Always pair `zwlr_layer_surface_v1_set_keyboard_interactivity` with `wl_surface_commit(m_surface)` and `m_connection.stopKeyRepeat()` on close |
| Assume first-open typing proves focus works | Reset close-time page/focus state deterministically so reopen N behaves identically to reopen 1 |

## Debug Order & Verification Matrix

Walk in order: **1. Verify compositor `keyboard_interactivity` + `focus(true)` event → 2. Count live `Input` instances → 3. Define the single ownership predicate → 4. Centralize assignment + explicit `setFocus(nullptr)` release → 5. Reset close-time and IME preedit state.**

| Lifecycle step | Expected signal (verify in `isolated-niri-verify` + `shell.log`) |
|---|---|
| First open | `opening input=1`, visible `Input` accepts typing immediately |
| Close & second open | Typing lands in the same visible `Input` without clicking; no leaked key repeat |
| Launcher ↔ in-surface preferences | `showPreferences` clears launcher focus; `PreferencesPage` focuses `search` (or active `rows[i].field`); `resumeLauncher` restores `editor` |
| Inactive peer | Non-current `Input` holds no focus and receives zero keystrokes |
| IME composition handoff | Switching or closing mid-preedit logs `preedit active=0` and never replays `Escape` or stale text on reopen |
