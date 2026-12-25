# Session Lock Daemon & PAM Traps

Applies whenever modifying `native/lock.{h,cpp}`, `native/lock_daemon_main.cpp`, `native/lock_client.h`, `native/lock_protocol.h`, `native/pam_helper*`, or `assets/pam.d/passwd`.

## 1. Process isolation & signal refusal

- `afloat-native-lock` runs detached (`POSIX_SPAWN_SETSID`) from sibling `/proc/self/exe`, with zero audio/PipeWire/aubio/tray/devices/launcher dependencies.
- Crashing, restarting, upgrading, or rolling back `afloat-native` never drops an active lock.
- **`afloat-native-lock` refuses `SIGTERM`, `SIGINT`, and `--quit-if-unlocked` whenever `lock.active() || lock.holdsDesktop()`** (logging `lock_sigterm_refused`).
- **Never `pkill -9 afloat-native-lock`**: killing the `ext-session-lock-v1` holder while locked leaves Niri in an unrecoverable magenta dead-lock state.
- Safe upgrade sequence:
  1. Confirm `~/.local/share/afloat/current/afloat-native-lock --is-locked` prints `unlocked`.
  2. Run `~/.local/share/afloat/current/afloat-native-lock --quit-if-unlocked`.
  3. Restart `afloat-native --shell` (its `LockClient` spawns the new sibling daemon).

## 2. `ext-session-lock-v1` rendering & transition choreography

- **Opaque floor from frame 1**: every lock surface must paint a fully opaque base on its very first commit so the desktop never flashes underneath.
- **Wave curtain z-order**: the 4-band entry/exit wave must sit above the opaque body (`zIndex` above body) and fade out as body reveal completes; otherwise the opaque body hides the sweep completely.
- **Surface lifecycle**: lock surfaces are destroyed on `unlock_and_destroy` and recreated fresh on each lock. Leave ~250 ms grace before starting timed entry choreography so compositor map latency does not swallow the animation.
- **Live workspace push/restore on daemon's own Niri socket**: `afloat-native-lock` drives Niri workspace push/restore and `LAYER_OVERLAY` wave handoff over its own `Niri` connection so workspaces still restore cleanly on unlock even if `afloat-native` died while locked.
- **Bar stand-down coordination**: `afloat-native` collapses the bar tightly (`150ms`) on lock stand-down and defers bar unfold until the lock daemon reports workspace restore complete (`standby` / `standby_clear` on `afloat-native-lock.sock`).

## 3. PAM helper & bundled config (`afloat-native-pam`, `assets/pam.d/passwd`)

- Only a verified success from `afloat-native-pam` may trigger `unlock_and_destroy`. `lock unlock` IPC only clears the input field / cancels pending prepare — it never bypasses PAM.
- Passwords travel strictly over the stdin binary pipe (`u8 version=1`, `u32 len`, bytes), are `secureClear`ed immediately, and are never logged.
- **Both `auth` and `account` stacks are mandatory in `assets/pam.d/passwd`**. Omitting `account` causes libpam to fall back to `/etc/pam.d/other` (`pam_deny.so`), rejecting every valid password. Both `release.py` and `deploy.py install` reject bundles missing either stack.
- Unprivileged `pam_acct_mgmt` returning `PAM_AUTHINFO_UNAVAIL` or `PAM_CRED_INSUFFICIENT` after `pam_authenticate` succeeds is tolerated by `pam_helper_main.cpp`.

## 4. Verification boundaries

- **Isolated testing**: pass a private `AFLOAT_PAM_CONFIG_DIR` containing `pam_permit.so` / `pam_deny.so` and stubbed `systemctl`/`loginctl` — never test against real PAM/faillock or real power actions.
- **Screenshot block**: Niri disables screenshots while a session lock is active. Verify lock protocol/state via `$XDG_RUNTIME_DIR/afloat-native-lock.log` and `WAYLAND_DEBUG=1`, and confirm visual presentation on real hardware via human-in-the-loop (HITL).
