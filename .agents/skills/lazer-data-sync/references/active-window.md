# Active Window & Workspace Live Sync (`native/niri.cpp`, `native/bar.cpp`)

Keep Niri `EventStream` payloads and derived bar state synchronized across window focus changes, workspace switches, and shell restarts.

## Architecture in Afloat Native

`Niri` (`native/niri.cpp`) maintains two non-blocking `AF_UNIX` (`SOCK_NONBLOCK | SOCK_CLOEXEC`) channels on `NIRI_SOCKET`, polled in the main Wayland loop via `addPoll()`, `dispatch()`, and `tick()`:
- **`stream`**: subscribes to `"EventStream"` (receives initial full snapshots, then incremental events; never sends another request on this socket).
- **`request`**: sends one-off `"Windows"` snapshots and queued actions (`FocusWorkspace`, `FocusWindow`, `CloseOverview`) without blocking the event stream.

Whenever derived `windows` or `workspaces` state changes, `Niri` increments `revision` so `BarScene` (`native/bar.cpp`) rebuilds the active-window slot and workspace badges.

## Verified Traps

1. **Unwrap `WindowsChanged` properly and handle it directly.** Both `"Windows"` replies (`Ok.Windows`) and `EventStream` `WindowsChanged` wrap the window array (`msg.at("WindowsChanged").at("windows")`). Handle `WindowsChanged` directly in `Niri::receive()` alongside `WindowOpenedOrChanged`, `WindowClosed`, `WindowFocusChanged`, `WorkspacesChanged`, `WorkspaceActiveWindowChanged`, `WorkspaceActivated`, and `WindowLayoutsChanged`. Relying only on incremental focus events misses bulk snapshot transitions.
2. **Refresh the window snapshot on `WorkspaceActivated` with an epoch guard.** Activating a workspace can change the focused window without delivering `WindowFocusChanged` in the same order. `Niri::receive()` handles `WorkspaceActivated` by incrementing `windowEpoch` and setting `refresh = true`, which triggers a `"Windows"` query on `request`. When the reply arrives, apply `replaceWindows()` **only** if `requestedEpoch == windowEpoch` so a slower snapshot never overwrites newer `EventStream` events.
3. **Only bump `revision` on real state changes.** `replaceWindows()` compares `next != state.windows` (and `WindowOpenedOrChanged` / `WorkspacesChanged` / `WindowLayoutsChanged` skip no-op diffs) before bumping `revision`, preventing redundant bar rebuilds and marquee resets.
4. **Disconnect clears stale topology and backs off cleanly.** On socket error/EOF, `Niri::disconnect()` closes both channels, clears `windows`/`workspaces`, bumps `revision`, traces `niri_disconnected retry_ms=2000`, and retries non-blockingly in `tick()`.
5. **Stale `NIRI_SOCKET` after restart (`connected=0`).** Agent shells often inherit an outdated `NIRI_SOCKET` path from an older Niri session. `afloat-native --shell` starts cleanly yet `bar_state` logs `connected=0` forever and active window / workspaces stay empty. Always discover the active socket before restarting the live shell:
   ```sh
   NIRI_SOCKET=$(ls -t /run/user/$UID/niri.*.sock | head -n 1)
   ```
   (See `native-platform-traps` for live restart discipline.)

## Reference Pattern (`native/niri.cpp`)

```cpp
} else if (msg.contains("WorkspaceActivated")) {
    // Update active/focused workspace flags...
    ++windowEpoch;
    refresh = true;
} else if (msg.contains("WindowsChanged")) {
    replaceWindows(*this, msg.at("WindowsChanged").at("windows"));
    ++windowEpoch;
    refresh = false;
    continue;
}
// On request channel reply:
if (fetching && requestedEpoch == windowEpoch && msg.contains("Ok"))
    replaceWindows(*this, msg.at("Ok").at("Windows"));
```

## Verification

1. Check `/tmp/afloat-native.log` (or isolated `shell.log`) for `event=niri_connected` and `event=bar_state connected=1 workspaces=<N> windows=<M> focus=<id>`.
2. Run `niri msg -j windows` to confirm live compositor window state matches the `bar_state` trace.
3. Switch both window focus within a workspace and across workspaces (including empty → populated and populated → populated) in `isolated-niri-verify` or the live session, confirming `active-window` title, `app_id`, and workspace active indicators follow every transition immediately.
