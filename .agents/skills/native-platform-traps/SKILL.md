---
name: native-platform-traps
description: "Use when hitting Afloat Native C++23 / Noctalia v5.7.0 / Wayland / lock-daemon issues: Noctalia stage_ui.py patch or meson build errors, release.py/deploy.py SHA256SUMS or __pycache__ rejections, bar_state connected=0 (stale NIRI_SOCKET), Wayland teardown SIGSEGV or flyout click-dismiss UAF, main-loop stalls, Pango metrics/baseline drift, Niri layer ordering, ConfigStore persistence, or afloat-native-lock / afloat-native-pam ext-session-lock-v1 and PAM behavior."
---

# Native Platform Traps

Platform specifics for Afloat Native (`native/`, C++23 + pinned **Noctalia v5.7.0** `e0a4374110154eda3c0d012f70a4e375f0f33a27`, four binaries: `afloat-native`, `afloat-native-lock`, `afloat-native-pam`, `afloat-native-ipc`).

## Route by topic

| Topic / Symptom | Reference |
|---|---|
| `build.sh` / `stage_ui.py` / `noctalia-*.patch`, private `nlohmann-json`/`stb` prefixes, `release.py`/`deploy.py` `SHA256SUMS` & `python3 -B`, stale `NIRI_SOCKET` (`bar_state connected=0`), `ConfigStore` / `config-lease:2`, `afloat-native-ipc` exit codes | [references/build-deploy-runtime.md](references/build-deploy-runtime.md) |
| `WaylandCallbackGuard` teardown order, deferred `flyoutDispatching` teardown, non-blocking poll loop + `eventfd` workers, `layer-shell.h` `namespace` clash, Pango `measure(r)`/cursor stops/leading, `noctalia-input`/`text` patches, Niri layer semantics | [references/wayland-noctalia.md](references/wayland-noctalia.md) |
| `afloat-native-lock` (`setsid` isolation, `ext-session-lock-v1`, SIGTERM refusal, `--quit-if-unlocked`, workspace push/restore, bar stand-down) and `afloat-native-pam` (`assets/pam.d/passwd` `auth`+`account` stacks) | [references/session-lock.md](references/session-lock.md) |

## Quick diagnostics

- **Logs**: `/tmp/afloat-native.log` (`mono_us=<us> event=<name> ...`), `$XDG_RUNTIME_DIR/afloat-native-lock.log`.
- **Mapped surfaces**: `niri msg -j layers` lists every active `wlr-layer-shell` surface by namespace and layer.
- **Lock state**: `~/.local/share/afloat/current/afloat-native-lock --is-locked` (`locked` / `unlocked`).
