---
name: lazer-data-sync
description: "Use when external data-driven UI in Afloat Native freezes, reverts, or flickers: active window title or app_id stops updating after window/workspace switch, Niri WindowsChanged arrives yet bar state stays stale, browser MPRIS artwork is blank or flickers on temp files, playerctld duplicates players or soft source switching fails to fall back on pause, lyrics blink on track change, or worker snapshots drop state on transient I/O errors. Covers native/niri.cpp, native/media.cpp, native/lyrics.cpp, native/sources.cpp, and native/devices.cpp."
---

# External Data Sources → Derived UI State

Data pipeline in Afloat Native: out-of-process sources (Niri `NIRI_SOCKET` `EventStream`, D-Bus MPRIS, web-lyrics bridge, sysfs/NetworkManager/BlueZ/UPower) → worker threads (`native/niri.cpp`, `native/media.cpp`, `native/lyrics.cpp`, `native/sources.cpp`, `native/devices.cpp`) → immutable snapshots drained via `eventfd` + `drain()` into UI scenes.

## Route by Symptom

| Symptom | Reference |
|---|---|
| Active window title or `app_id` stops updating on window/workspace switch, `WindowsChanged` arrives without updating the bar, or restarted shell logs `bar_state connected=0` | [references/active-window.md](references/active-window.md) |
| Browser MPRIS artwork is blank or flickers on volatile temp files, `playerctld` duplicates sources, soft source switch fails to fall back on pause, or lyrics blink on track change | [references/browser-media.md](references/browser-media.md) |

## Pipeline Patterns & Key Facts

- **Triage order**: inspect raw payloads and `mono_us=... event=...` traces in `/tmp/afloat-native.log` (or isolated `shell.log`) → check wire-envelope parsing and non-blocking worker subscriptions → check `eventfd` wakeups and `drain()` `revision` increments.
- **Stale beats wrong**: transient socket/D-Bus/sysfs/helper errors retain the last valid snapshot (optionally recording an error field) and retry with bounded backoff; state clears only on explicit disconnect/removal (bus close or empty `NameOwnerChanged`).
- **Readiness gating**:
  - `Media::Worker` skips peers in `Playback::Unknown` until `GetAll` returns and ignores out-of-date async replies (`native/media.cpp`).
  - `Niri::receive()` applies a `"Windows"` snapshot only when `requestedEpoch == windowEpoch` (`native/niri.cpp`).
  - `Devices` gates dependent battery/threshold metrics on `b.ready` (`native/devices.cpp`).
- **Wire wrappers & states**: unwrap named envelopes (`WindowsChanged.windows`) before indexing; distinguish explicit empty `""` from missing/`Unknown`; normalize track identity (`native/lyrics.cpp`, `native/media.cpp`) to avoid `revision` churn; use 64-bit monotonic time (`micros()` / `g_get_monotonic_time()`) for rankings, timeouts, and backoffs.

Related: `native-platform-traps` (non-blocking poll loop, stale `NIRI_SOCKET`, `python3 -B`, `ConfigStore`).
