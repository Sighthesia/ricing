#!/usr/bin/env bash
# Run only underneath the private controls lab; target the existing config
# name with a disposable registration and a disposable state namespace.
set -euo pipefail
r=${XDG_RUNTIME_DIR:-}
if [[ ${AFLOAT_ISOLATED_NIRI:-} != 1 || ${AFLOAT_PRIVATE_SESSION:-} != 1 ||
      $r != /tmp/afloat-niri.*/runtime || ! -S $r/${WAYLAND_DISPLAY:-} ||
      ${NIRI_SOCKET:-} != "$r"/niri.*.sock || ! -S $NIRI_SOCKET ||
      ${PULSE_SERVER:-} != "unix:$r/pulse/native" || ${DBUS_SYSTEM_BUS_ADDRESS:-} != unix:path=/nonexistent ||
      $HOME != "${r%/runtime}/home" || $XDG_CONFIG_HOME != "${r%/runtime}/config" ||
      $XDG_CACHE_HOME != "${r%/runtime}/cache" || $XDG_STATE_HOME != "${r%/runtime}/state" ]]; then
    echo 'Run in isolated-session + isolated-niri-run + controls-session.' >&2
    exit 2
fi
unset AFLOAT_LOCK_SELFTEST
export AFLOAT_WINDOW_HINT_TRIGGER_DISABLE=1 XDG_SESSION_ID="$(basename "${r%/runtime}")" GSETTINGS_BACKEND=memory
root=$(git rev-parse --show-toplevel)
cfg=$XDG_CONFIG_HOME/quickshell/afloat
mkdir -p "$(dirname "$cfg")"
ln -s "$root" "$cfg"
# Model an existing, empty desktop profile. Never copy a user's notification
# state, clipboard, calendar or app history into a recording.
mkdir -p "$HOME/.config/afloat" "$XDG_CACHE_HOME/afloat"
for name in calendar-events world-clocks; do
    printf '[]\n' >"$HOME/.config/afloat/$name.json"
done
for name in ticktick calendar-overrides; do
    printf '{}\n' >"$HOME/.config/afloat/$name.json"
done
for name in clipboard-first-seen clipboard-metadata; do
    printf '{}\n' >"$XDG_CACHE_HOME/afloat/$name.json"
done
# Represent a shell reload, not the first login. When the private Niri
# socket is present it takes precedence over XDG_SESSION_ID in LockLogic.
for entry in "$cfg/shell.qml" "$root/shell.qml"; do
    key=$(printf '%s' "$entry" | md5sum | cut -d' ' -f1)
    dir=$XDG_CACHE_HOME/quickshell/by-shell/$key
    state=$XDG_STATE_HOME/quickshell/by-shell/$key
    mkdir -p "$dir" "$state"
    for name in launch-counts calendar-reminders ticktick-cache media-art-cache; do
        printf '{}\n' >"$dir/$name.json"
    done
    printf '{}\n' >"$state/launcher.json"
    printf '{}\n' >"$state/layout.json"
    printf '%s\n' '{"appearance":{"colorScheme":"dark","themeAdaptation":false,"enableBlur":false}}' >"$state/settings.json"
    printf '%s' "$NIRI_SOCKET" >"$dir/startup-lock-session"
done
exec "$@"
