---
name: isolated-niri-verify
description: "Use when diagnosing or verifying Afloat Wayland surfaces in disposable Niri: hover/popup transitions, pointer hit testing, reveal/clipping, overlay ordering, layer-shell mapping, real D-Bus tray menus, or compositor-dependent geometry. Isolates the runtime from the live session."
---

# Isolated Niri verification

Use a private **Niri + Wayland + Xvfb session** to inspect real Quickshell `PanelWindow` surfaces, input regions, pointer delivery and D-Bus menu loaders without mapping into the user's desktop. This complements `scripts/check-shell.sh`; it does not replace the live log gate for source changes and services.

## Choose the environment

- Ordinary edits: use the repository's normal `check-shell.sh` workflow.
- A regression whose contract is a Wayland surface, layer-shell mask, hit test, compositor stacking, hover/reveal handoff, or a real tray menu: use this isolated profile first; it is now the default reproduction environment for that symptom.
- A result that depends on the real session's compositor config, installed app, actual pointer route, global hotkeys, lock ownership, or host D-Bus services must still be verified on the live desktop. Ask the user to reproduce there, or report the environmental boundary.

## Launch an isolated session

Use the reusable runner from the repository root, in a dedicated worktree when there are concurrent edits:

```bash
.agents/skills/isolated-niri-verify/scripts/isolated-session.sh \
  .agents/skills/isolated-niri-verify/scripts/isolated-niri-run.sh \
  <probe.qml> <absolute-log-path> [session-fixture.py]
```

The wrapper uses a private D-Bus policy without auto-activation directories. Bare `dbus-run-session` may auto-activate portals from the live desktop; those services can claim focus or display in the wrong compositor.

The runner must:

1. create an isolated `XDG_RUNTIME_DIR`, `XDG_CONFIG_HOME`, `XDG_CACHE_HOME` and `XDG_STATE_HOME`;
2. unset inherited `WAYLAND_DISPLAY`, `WAYLAND_SOCKET`, `NIRI_SOCKET` and `DISPLAY` before starting Xvfb/Niri;
3. create a private X11 display with `Xvfb -displayfd`, then start nested Niri using a temporary config;
4. wait for its private `wayland-*` socket and run `env -u NIRI_SOCKET QT_QPA_PLATFORM=wayland qs -p <absolute-probe>`;
5. own and terminate only its Niri/Xvfb/fixture PIDs via a `trap`; never use broad `pkill` or operate on the live shell;
6. preserve the probe log and fixture log at caller-selected paths.

A session fixture requires the private-session wrapper, lives only for this invocation, and must use a private rendezvous path. The runner sets a temporary `HOME` as well as XDG dirs to prevent Quickshell services from writing into the desktop user's config. Export only required read-only assets explicitly (for example, `QML_IMPORT_PATH=<worktree>` if the probe needs the Afloat Beat plugin). `NIRI_SOCKET` is scoped to the nested Niri process: it is removed for Quickshell startup so Niri-specific service connections fall back cleanly; callers must not inherit the live socket.

## Build a probe that proves a behavior

- Import the real component from the worktree and drive the public methods or real pointer events. For frame timing, sample at 10–16 ms, faster than the normal 120 ms hover debug polling, and record **wall time, scenario, progress, bounds, visibility and owner** in each row.
- Measure the composed geometry: actual visible rectangles after intersecting every clipped ancestor, plus the content/rail face sizes and the owning viewport. Do not infer paint from `opacity`, `visible`, or declared width alone.
- Record both the surface frame and input contract. Check `regionRect`, input-region commit count, hit-owner events, submenu phase and final intent. A visually plausible frame is not evidence that input remains valid.
- Compare the same deterministic probe on the unmodified `HEAD` and candidate source, in separate worktrees with isolated runtimes. Use identical timing/data. Report counts and numeric deltas; retain raw logs and a small re-runnable parser.
- For provider data, use `scripts/tray-dbus-fixture.py`: it exposes two StatusNotifierItem handles and nested `com.canonical.dbusmenu` entries. Extend a disposable fixture copy to exercise async empty → partial → complete layouts or menu handoffs. Never pass a plain JS object as a native `QsMenuHandle`; it is strongly typed.
- Exercise both bar orientations, wide/narrow menu pairs, delayed/empty payloads, rapid A→B→C, close/reopen, reduced motion, and input after settling as relevant. A shortened probe that misses a branch must be labelled accordingly.

## Read the log and accept

1. Confirm the isolated shell says `Configuration Loaded`; inspect all QML/JS errors in the probe log.
2. Run the per-frame parser against baseline and candidate. Require the exact regression signature to be red on baseline and green on candidate.
3. Validate terminal state, not just mid-flight shape: correct menu remains, outgoing face unmounted, reduced motion reaches its final geometry, and no reveal/outgoing/height lag is left running.
4. Confirm region/commit count changes only for discrete geometry/menu changes, not once per animation frame.
5. After source changes, have the live shell reload or restart and run `scripts/check-shell.sh`. If that desktop step was not performed, say so. An isolated run cannot establish that the live shell loaded the same source or host services are healthy.

When diagnosing an intermittent visual issue, read `.agents/skills/regression-proof/SKILL.md` first; when a visible frame is clipped during reveal, use `.agents/skills/lazer-motion-perf/references/reveal-before-clip.md`. If a dependency, host service, platform version or data source is simulated rather than real, call that out explicitly.
