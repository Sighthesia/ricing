# Isolated Lock Daemon & Teardown Crash Fix

## Hard Constraints
- `afloat-native-lock` owns `ext-session-lock-v1` in its own OS process detached from `afloat-native --shell` (`setsid` / separate session) so crashing, restarting, or upgrading the desktop shell NEVER terminates the lock holder.
- Zero visual, placement, or motion regression: preserve the Niri live workspace push/restore + `LAYER_OVERLAY` wave reveal/exit + bar stand-down/unfold choreography across the shell <-> lock-daemon socket.
- Minimal dependencies in `afloat-native-lock`: Wayland, GL/EGL, Noctalia UI, `gio-unix-2.0`, `threads`, `niri.cpp`, `clock_placement.cpp`, `lock.cpp`, `session_actions.cpp`, `palette.cpp`, `theme_schedule.cpp`, `config_snapshot.cpp`, `bar_state.cpp`. No PulseAudio, PipeWire, aubio, tray, notifications, Bluetooth/network polling, app index, lyrics bridge, or spectrum.
- Signal safety: while `lock->active()` or `lock->holdsDesktop()`, `afloat-native-lock` MUST ignore/refuse `SIGTERM` and `SIGINT` (log `lock_sigterm_refused`), exiting only when unlocked or after normal compositor unlock.
- Fail-safe locking: if the shell is disconnected or unresponsive, locking MUST still succeed (standby wait bounded by `LockScreen`'s existing standdown deadline). Workspace push/restore runs on `afloat-native-lock`'s own `Niri` connection so unlocking restores workspaces even if the shell died while locked.
- Teardown crash fix: `main.cpp` MUST clear `wayland` output lifecycle/change callbacks via an RAII scope guard before `barHost` can be destroyed, preventing SIGSEGV in `WaylandConnection::cleanup` -> `Devices::notifyOutputsChanged` on exception unwind.
- Backwards-compatible IPC: `afloat-native-ipc lock lock|unlock|isLocked` continues to work identically (routing through `afloat-native-lock`).
- Release packaging: `meson.build` builds `afloat-native-lock`; `release.py` ships `afloat-native-lock` + `.NEEDED` + manifest SHA256.
- Safe restart: never `pkill` a locked daemon; verify `isLocked` first (and killing `afloat-native` never touches `afloat-native-lock`).

## Acceptance Criteria
- [x] `AC-01` `afloat-native-lock` compiles cleanly and is packaged by `release.py` with verified `.NEEDED` and `SHA256SUMS`.
- [x] `AC-02` `afloat-native-lock` runs as its own detached process (`setsid`), creates `$XDG_RUNTIME_DIR/afloat-native-lock.sock` (single-instance `.lock`), and links zero audio/tray/dbusmenu/notification libraries.
- [x] `AC-03` Launching/killing/restarting `afloat-native --shell` leaves `afloat-native-lock` running untouched with the same PID.
- [x] `AC-04` Locking via `afloat-native-ipc lock lock` (or launcher `builtin:cmd-lock`) triggers `afloat-native-lock` to acquire `ext-session-lock-v1`, sends `standby 1 0` to shell, pushes Niri workspace via daemon's own `Niri` socket, renders lock surfaces, and answers `isLocked` = `locked` (CLI convention matching existing `unlocked`/`locked` protocol).
- [x] `AC-05` Sending `SIGTERM` to `afloat-native-lock` while locked does NOT exit the daemon (`lock_sigterm_refused`), and `--quit-if-unlocked` refuses while locked, preventing Niri magenta dead-lock.
- [x] `AC-06` Killing `afloat-native --shell` while `afloat-native-lock` holds the lock (in isolated Niri) keeps the lock surface alive and interactive; restarting `afloat-native --shell` reconnects cleanly and receives live lock state (`standby 1 0` / `owned=1`).
- [x] `AC-07` `main.cpp` clears `wayland` output callbacks in an RAII guard before `barHost` destruction so exception unwind cannot segfault in `Devices::notifyOutputsChanged`.
- [x] `AC-08` `afloat-native-ipc lock isLocked` returns accurate state both when unlocked (`unlocked`) and locked (`locked`), `lock.unlock` IPC clears input without bypassing PAM, and `AFLOAT_LOCK_SELFTEST=1` unlocks cleanly + unfolds bar + exits cleanly on `--quit-if-unlocked` in isolated Niri (never run on live session).
- [x] `AC-09` Clean live deployment (`release.py` + `deploy.py install`) and live shell restart with `afloat-native-lock` running and `isLocked=unlocked` confirmed.
