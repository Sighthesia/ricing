Read [AGENTS.md](AGENTS.md) for architecture, build/deploy commands, and runtime paths.

`main` is the native **C++23 / Noctalia v5.7.0** Wayland shell (`native/`, binaries `afloat-native`, `afloat-native-lock`, `afloat-native-pam`, `afloat-native-ipc`). Legacy Quickshell files remain only for rollback, managed host, and shared assets (`quickshell` branch holds QML development).

## Skills (`.agents/skills/`)

| Skill | Scope |
|---|---|
| [native-platform-traps](.agents/skills/native-platform-traps/SKILL.md) | Build/deploy (`Noctalia v5.7.0`, `release.py`/`deploy.py`, `NIRI_SOCKET`, `ConfigStore`), Wayland/Noctalia quirks, and `afloat-native-lock`/`afloat-native-pam`. |
| [lazer-ui-style](.agents/skills/lazer-ui-style/SKILL.md) | Visual tokens & geometry (`native/style.h`, `native/feedback.h`, shape hierarchy, luminance ladder, flashes, scroll physics, settings panel, tray submenu motion). |
| [osu-lazer-ui-reference](.agents/skills/osu-lazer-ui-reference/SKILL.md) | Upstream osu!lazer exact colors, typography, durations, easing, and component specs mapped to Afloat Native. |
| [lazer-surface-debugging](.agents/skills/lazer-surface-debugging/SKILL.md) | Blank surfaces, `wl_surface` input regions, pointer starvation/flicker, focus/IME loss, Pango measurement/clipping, overflow hit-testing, owner splits. |
| [lazer-motion-perf](.agents/skills/lazer-motion-perf/SKILL.md) | Resize jank, fractional-scale stepping, async region lag, reveal/clip, cold prewarm, startup reveal, marquee exit, popup handoff, trail wake, aubio spectrum. |
| [lazer-data-sync](.agents/skills/lazer-data-sync/SKILL.md) | Niri active-window sync, browser MPRIS source switching/pause fallback/volatile artwork/lyrics bridge, worker-thread snapshots. |
| [isolated-niri-verify](.agents/skills/isolated-niri-verify/SKILL.md) | Disposable Niri/Xvfb + private D-Bus/PipeWire/tray lab (`scripts/isolated-niri-run.sh --command`, `scripts/native-lab/`). |
