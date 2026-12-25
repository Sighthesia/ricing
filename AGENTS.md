# Agent Instructions

## Project

Afloat is a native **C++23** Wayland desktop shell for **Niri**, built on a pinned **Noctalia v5.7.0** UI/renderer export (`wlr-layer-shell-unstable-v1`, `ext-session-lock-v1`, EGL/GLES2, Cairo/Pango, GIO, libpulse, PipeWire, aubio, libpam), styled after osu!lazer ("sharp").

`main` is the native release branch. Legacy Quickshell files (`shell.qml`, `modules/`, `services/`) remain in `main` as rollback target (`deploy.py rollback-quick`), managed-child host (`NativeBridge`), and shared build/runtime assets (`LauncherCategories.js`, icons, color schemes, Python helpers). Quickshell development lives on branch `quickshell`.

## Architecture

### Binaries (`native/meson.build`)
- `afloat-native` — main Wayland shell (`--shell` full desktop; no args standalone launcher; `--inspect-config`, `--stage-config`, `--config-set`, `warm`, `--managed-{launcher,shell}`).
- `afloat-native-lock` — detached (`setsid`) minimal `ext-session-lock-v1` daemon (no audio/media/tray/launcher deps), spawned by `LockClient` in `afloat-native --shell`; survives shell restarts/crashes.
- `afloat-native-pam` — minimal `libpam` stdin/stdout auth helper invoked by `afloat-native-lock`.
- `afloat-native-ipc` — `AF_UNIX`/`SOCK_DGRAM` client (`afloat-native-ipc <target> <method> [arg]`; 28 routes in `native/ipc_protocol.h`).

### Layout (`native/`)
- **UI & Surfaces**: `bar.{h,cpp}`, `controls.{h,cpp}` (flyouts, tray/submenu, toasts, media overlay, context menu), `right_sidebar*.{h,cpp}`, `panel.{h,cpp}` + `cards.{h,cpp}`, `preferences.{h,cpp}` + `standalone_prefs.{h,cpp}`, `wallpaper.{h,cpp}`, `lock.{h,cpp}` + `lock_daemon_main.cpp`.
- **Services**: `niri`, `devices`, `bar_state`, `audio`, `tray`, `notices`, `media`, `lyrics`, `spectrum`, `calendar_store`, `apps`, `sources`, `launch_history`, `palette`, `theme_schedule`, `app_theme`, `appearance_sources`, `clock_placement`, `session_actions`.
- **Tokens & Config**: `style.h` (`lazer::` colors, durations, easing, `Tween`, `reducedMotion()`), `feedback.h` (`Look`, `Pulse`, `SliderTick`), `launcher_motion.h` (`Trail`, `Arrival`), `fullscreen_reveal.h`, `config_snapshot` / `config_store` / `config_lease`, `resources.h`.

### Runtime Paths
- **Releases**: `~/.local/share/afloat/{mode,current,previous,releases/<afloat8>-<bin8>/}`. Niri spawns `~/.local/share/afloat/current/afloat-native --shell` and binds `~/.local/share/afloat/current/afloat-native-ipc`.
- **Config** (`AFLOAT_STATE_DIR` override): `~/.local/state/quickshell/by-shell/<md5(~/.config/quickshell/afloat/shell.qml)>/` (`settings.json`, `layout.json`, `launcher.json`, `.backups/`). Native launch history: `~/.local/state/afloat/native/launch-history.json`.
- **Sockets & logs**: `$XDG_RUNTIME_DIR/afloat-native{,-lock}.sock`, `/tmp/afloat-native.log` (`mono_us=... event=...`), `$XDG_RUNTIME_DIR/afloat-native-lock.log`.

## Build, Deploy & Verification

- **Dev build** (requires Noctalia v5.7.0 `e0a4374110154eda3c0d012f70a4e375f0f33a27`; pass `CPATH`/`PKG_CONFIG_PATH`/`CMAKE_PREFIX_PATH` if `nlohmann-json` or `stb` live in a private prefix):
  ```bash
  JOBS=4 native/build.sh /path/to/noctalia-v5.7.0 /path/to/stage
  # Incremental rebuild in an existing stage:
  meson compile -C /path/to/stage/build
  ```
- **Immutable release & atomic deploy** (`release.py` expects clean git status on tracked `native/` + assets; `deploy.py` checks `SHA256SUMS`, PAM config, and `--inspect-config` before flipping `current`/`previous`/`mode`):
  ```bash
  JOBS=4 python3 native/release.py /path/to/noctalia-v5.7.0 /path/to/stage /path/to/bundle
  /usr/bin/python3 native/deploy.py --root ~/.local/share/afloat {status --json | install <bundle> | rollback-native | rollback-quick}
  ```
- **Verification**: no automated test suite is kept in this repo (`scripts/check-shell.sh` is Quickshell-only). Typical verification is `meson compile`, disposable Niri/Xvfb (`scripts/isolated-session.sh` + `scripts/isolated-niri-run.sh --command` + `scripts/native-lab/`), and structured `mono_us=... event=...` traces in `/tmp/afloat-native.log` or `$XDG_RUNTIME_DIR/afloat-native-lock.log`.
- **Live session notes**:
  - `afloat-native.sock.lock` enforces a single shell instance; restart the existing instance rather than launching a second one.
  - Agent shells can inherit a stale `NIRI_SOCKET`, causing `bar_state connected=0`; resolve the active socket via `ls -t /run/user/$UID/niri.*.sock | head -n 1`.
  - Restarting `afloat-native --shell` leaves detached `afloat-native-lock` untouched. Killing `afloat-native-lock` with `SIGKILL` while locked leaves Niri in magenta dead-lock; upgrade it only when `current/afloat-native-lock --is-locked` prints `unlocked`, stopping it via `--quit-if-unlocked`.

## Key Native Facts

- **Noctalia staging**: `native/stage_ui.py` exports `lib/` + `src/system/{icon_resolver,freedesktop_key_file}` from upstream Noctalia and applies `noctalia-input.patch` / `noctalia-text.patch` (`patch -F0`) inside the build stage without modifying upstream.
- **Event loop**: the Wayland `poll` loop is non-blocking; sysfs, D-Bus, Python helpers, `fc-list`, and palette extraction run on worker threads communicating via `eventfd`/pipes.
- **Teardown order**: `WaylandCallbackGuard` is declared *after* surface/service owners so callbacks detach before `WaylandConnection::cleanup()`.
- **Config persistence**: `ConfigStore` merges targeted JSON paths via `nlohmann::ordered_json` (preserving unknown keys, order, duplicates, and `.backups/`); projected `BarSettings` is read-only.
- **Immutable bundles**: bundled Python helpers are invoked with `python3 -B` so `__pycache__` does not pollute `releases/<id>/` and fail `SHA256SUMS`; binaries anchor resources via `/proc/self/exe`.
- **Wayland headers & layers**: `layer-shell.h` is wrapped with `#define namespace layer_namespace` / `#undef namespace`. Two surfaces in the same `wlr-layer-shell` layer have compositor-chosen stacking; shared edge decorations are painted by the surface owning those pixels.
- **Commits & style**: English Conventional Commits (`feat(bar): ...`, `fix(media): ...`). Shared tokens live in `native/style.h` and `native/feedback.h`.

## Skills (`.agents/skills/`)

Read `SKILL.md` first, then only the relevant `references/` file.

- `native-platform-traps` — Build/stage/deploy (`Noctalia v5.7.0`, `release.py`/`deploy.py`, `NIRI_SOCKET`, `ConfigStore`), Wayland/Noctalia quirks (`WaylandCallbackGuard`, deferred flyout teardown, Pango metrics, Niri layers), and `afloat-native-lock`/`afloat-native-pam` (`ext-session-lock-v1`, PAM `account` stack).
- `lazer-ui-style` — osu!lazer "sharp" visual specs: shape hierarchy, color luminance ladder, `native/style.h` + `native/feedback.h` tokens/flashes, crescent revert button, scroll physics, settings panel, and tray submenu motion.
- `osu-lazer-ui-reference` — Exact upstream osu!lazer design numbers (palette, typography, durations, easing, toolbar, sidebar, dialogs, context menu) mapped to Afloat Native.
- `lazer-surface-debugging` — Diagnosing mapped-yet-blank surfaces, `wl_surface` input regions, pointer starvation/flicker, reopen focus/IME replay, clipping/Pango measurement, overflow hit-testing, and owner-split regressions.
- `lazer-motion-perf` — Diagnosing surface resize jank, fractional-scale stepping, async region lag, reveal/clip timing, cold prewarm, startup reveal, marquee exit/interruption, popup handoff, trail wake, and in-process aubio beat/spectrum sync.
- `lazer-data-sync` — Niri `WindowsChanged`/workspace active-window sync, browser MPRIS source switching/pause fallback/volatile artwork crossfade/lyrics bridge, and worker-thread snapshot consistency.
- `isolated-niri-verify` — Disposable Niri/Xvfb + private D-Bus/PipeWire/tray verification (`scripts/isolated-session.sh`, `scripts/isolated-niri-run.sh --command`, `scripts/native-lab/`, `scripts/afloat-native-session`).
