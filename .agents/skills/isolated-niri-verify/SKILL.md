---
name: isolated-niri-verify
description: "Use when running or inspecting Afloat Native Wayland surfaces in disposable Niri/Xvfb: hover/popup transitions, pointer hit testing, reveal/clipping, overlay ordering, layer-shell mapping, real D-Bus tray menus, PipeWire audio controls lab, or GPU frame-timing comparisons."
---

# Isolated Niri Verification

Disposable **Niri + Wayland + Xvfb** (and KWin/Xwayland real-GPU) runners under `scripts/` for testing `afloat-native` surfaces, input regions, pointer routing, PipeWire controls, and D-Bus tray menus without touching the live session.

## Core Wrappers (`scripts/`)

- `scripts/isolated-session.sh` — starts a private D-Bus with `scripts/private-session-bus.xml` (no portal auto-activation) and unblocks `INT`/`TERM`.
- `scripts/isolated-niri-run.sh --command <cmd...>` — allocates a fresh `/tmp/afloat-niri.XXXXXX` (`HOME`, `XDG_*`), unsets live `WAYLAND_DISPLAY`/`WAYLAND_SOCKET`/`NIRI_SOCKET`/`DISPLAY`, launches `Xvfb` + nested `niri`, waits for private `wayland-*`, and cleans up its own process groups on exit.
  - Env flags: `AFLOAT_LAB_SCALE=1.25` (fractional scale), `AFLOAT_LAB_BIND=1` (binds `Super+Space` to `$AFLOAT_NATIVE toggle`).
  - Runs the command with `env -u NIRI_SOCKET`; full-shell wrappers below locate the private `niri.*.sock` inside `$XDG_RUNTIME_DIR`.

## Native Lab Profiles (`scripts/native-lab/`)

Run from repo root with `AFLOAT_NATIVE=/path/to/afloat-native` and a fresh output directory:

```bash
# 1. Visual scene / IME / activation capture (modes: default | ime | activate)
AFLOAT_NATIVE=/path/to/afloat-native AFLOAT_LAB_BIND=1 \
  scripts/isolated-session.sh scripts/isolated-niri-run.sh --command \
  python3 scripts/native-lab/capture.py /tmp/afloat-scenes
# Optional env: AFLOAT_LAB_SCALE=1.25, AFLOAT_INDEX_DELAY_MS=0, AFLOAT_REDUCED_MOTION=1

# 2. Candidate release session end-to-end (deploy.py root)
AFLOAT_DEPLOY_ROOT=/tmp/private-deploy-root \
  scripts/isolated-session.sh scripts/isolated-niri-run.sh --command \
  scripts/afloat-native-session
```

- `scripts/native-lab/controls-session.sh` — starts private `pipewire` + `wireplumber` (hardware discovery off) + `pipewire-pulse` + null sinks/mic + `scripts/tray-dbus-fixture.py` (two `StatusNotifierItem` handles + nested `com.canonical.dbusmenu`), wires private `NIRI_SOCKET`, and isolates `DBUS_SYSTEM_BUS_ADDRESS`.
- `scripts/native-lab/desktop-session.sh` — runs inside `controls-session.sh`, seeds empty `settings.json`/`layout.json`/`launcher.json`, and writes `startup-lock-session` to skip boot lock.
- `scripts/native-lab/compare.py [--shell] [--baseline-native <bin>] [--light-ipc]` — runs on private KWin virtual output + Xwayland (`virtual.py`) for real hardware GPU measurements instead of `llvmpipe`.
- `scripts/native-lab/sample.py {native|qml|full} <out> <wait_s> <idle_s>` (set `AFLOAT_NATIVE_SHELL=1` for `--shell`) + `python3 scripts/native-lab/report.py <dir...>` — timing, PSS/SwapPss, and `data/shell.log` summaries.

## Diagnostics & Boundaries

- **Logs & baseline checks**: inspect `mono_us=... event=...` lines in `shell.log` alongside `niri msg -j layers` and `grim` captures; for elusive races, compare unmodified `HEAD` vs candidate binaries under identical timing and repeat noisy runs 3×.
- **Live-only boundaries** (cannot be observed in isolation): host Niri config, real PAM/faillock, physical monitor refresh/scale (`eDP-1` 90Hz/1.75×), hardware battery/ACPI/Bluetooth/Wi-Fi, and host D-Bus portals.
