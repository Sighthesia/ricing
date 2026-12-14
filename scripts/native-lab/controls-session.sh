#!/usr/bin/env bash
# Interactive controls lab: never discover the desktop's sound server or devices.
set -euo pipefail
run=${XDG_RUNTIME_DIR:-}
if [[ ${AFLOAT_PRIVATE_SESSION:-} != 1 || ${AFLOAT_ISOLATED_NIRI:-} != 1 || $run != /tmp/afloat-niri.*/runtime ||
      ! -S $run/${WAYLAND_DISPLAY:-} || -n ${NIRI_SOCKET:-} || -z ${DBUS_SESSION_BUS_ADDRESS:-} ||
      ! -s $run/display || ${DISPLAY:-} != ":$(cat "$run/display")" ]]; then
    echo "Use isolated-session.sh isolated-niri-run.sh --command" >&2
    exit 2
fi
sockets=("$run"/niri.*.sock)
[[ ${#sockets[@]} == 1 && -S ${sockets[0]} && ! -L ${sockets[0]} ]]
export NIRI_SOCKET=${sockets[0]} DBUS_SYSTEM_BUS_ADDRESS=unix:path=/nonexistent
export PIPEWIRE_RUNTIME_DIR="$run" PIPEWIRE_REMOTE=pipewire-0 PULSE_RUNTIME_PATH="$run/pulse"
export PULSE_SERVER="unix:$run/pulse/native" AFLOAT_PROBE_RENDEZVOUS="$run/ready"
unset PIPEWIRE_CONFIG_DIR PIPEWIRE_CONFIG_NAME WIREPLUMBER_CONFIG_DIR PULSE_COOKIE AFLOAT_TRAY_EXTERNAL_WATCHER
mkdir -p "$PULSE_RUNTIME_PATH"
pids=()
cleanup() {
    local pid
    for pid in "${pids[@]}"; do kill -TERM "$pid" 2>/dev/null || true; done
    wait || true
}
trap cleanup EXIT
# Keep standard policy (default selection, links), disable all hardware discovery.
sed -E 's/(hardware\.(audio|bluetooth|video-capture)) = required/\1 = disabled/g' \
    /usr/share/wireplumber/wireplumber.conf > "$run/isolated.conf"
pipewire >"$run/pipewire.log" 2>&1 &
pids+=("$!")
for _ in {1..80}; do [[ -S "$run/pipewire-0" ]] && break; sleep .05; done
wireplumber -c "$run/isolated.conf" >"$run/wireplumber.log" 2>&1 &
pids+=("$!")
pipewire-pulse >"$run/pulse.log" 2>&1 &
export AFLOAT_LAB_PULSE_PID=$!
pids+=("$AFLOAT_LAB_PULSE_PID")
/usr/bin/python3 scripts/tray-dbus-fixture.py "$run/ready" "$run/tray.log" >"$run/fixture.log" 2>&1 &
export AFLOAT_LAB_TRAY_PID=$!
pids+=("$AFLOAT_LAB_TRAY_PID")
for _ in {1..80}; do [[ -S "$run/pulse/native" && -s "$run/ready" ]] && break; sleep .05; done
[[ -S "$run/pulse/native" && -s "$run/ready" ]]
pactl load-module module-null-sink sink_name=studio sink_properties=device.description=Studio
pactl load-module module-null-sink sink_name=headset sink_properties=device.description=Headphones
pactl load-module module-remap-source master=studio.monitor source_name=mic source_properties=device.description=Microphone
for _ in {1..80}; do pactl list short sources | grep -qw mic && break; sleep .05; done
pactl set-default-sink studio
pactl set-sink-volume studio 62%
pactl set-sink-volume headset 38%
pacat --playback --client-name=Player --stream-name=Music --raw /dev/zero >"$run/player.log" 2>&1 &
pids+=("$!")
"$@"
