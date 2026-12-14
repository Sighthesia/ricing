#!/usr/bin/env bash
# Run a real Quickshell surface in disposable Niri/Xvfb without touching live Wayland.
set -euo pipefail

command_mode=false
if [[ ${1:-} == --command && $# -ge 2 ]]; then
    command_mode=true
    shift
elif (( $# < 2 || $# > 3 )); then
    printf 'Usage: %s <probe.qml> <log-path> [session-fixture.py]\n' "$0" >&2
    exit 2
fi

repo=$(git rev-parse --show-toplevel)
helper=
probe_copy=
if ! $command_mode; then
    probe_source=$(realpath "$1")
    log=$(realpath -m "$2")
    helper=${3:-}
    if [[ -n $helper ]]; then helper=$(realpath "$helper"); fi
    if [[ "$(dirname "$probe_source")" == "$repo" ]]; then
        probe=$probe_source
    else
        probe="$repo/.afloat-isolated-probe-$$.qml"
        cp "$probe_source" "$probe"
        probe_copy=$probe
    fi
    mkdir -p "$(dirname "$log")"
fi

sandbox=$(mktemp -d /tmp/afloat-niri.XXXXXX)
printf 'isolated_runtime=%s\\n' "$sandbox" >&2
export XDG_RUNTIME_DIR=$sandbox/runtime
export XDG_CONFIG_HOME=$sandbox/config
export XDG_CACHE_HOME=$sandbox/cache
export XDG_STATE_HOME=$sandbox/state
export XDG_DATA_HOME=$sandbox/data
export HOME=$sandbox/home
mkdir -p "$HOME" "$XDG_RUNTIME_DIR" "$XDG_CONFIG_HOME" "$XDG_CACHE_HOME" "$XDG_STATE_HOME" "$XDG_DATA_HOME"
unset WAYLAND_DISPLAY WAYLAND_SOCKET NIRI_SOCKET DISPLAY
export AFLOAT_ISOLATED_NIRI=1
export QML_IMPORT_PATH="$repo${QML_IMPORT_PATH:+:$QML_IMPORT_PATH}"

xvfb_pid=
niri_pid=
helper_pid=
cleanup() {
    local pid
    for pid in "$helper_pid" "$niri_pid" "$xvfb_pid"; do
        if [[ -n $pid ]]; then
            kill -TERM -- "-$pid" 2>/dev/null || kill -TERM "$pid" 2>/dev/null || true
            wait "$pid" 2>/dev/null || true
        fi
    done
    if [[ -n $probe_copy ]]; then rm -f -- "$probe_copy"; fi
}
trap cleanup EXIT INT TERM

setsid Xvfb -displayfd 3 -screen 0 1680x1000x24 -nolisten tcp \
    3>"$XDG_RUNTIME_DIR/display" >"$XDG_RUNTIME_DIR/xvfb.log" 2>&1 &
xvfb_pid=$!
for _ in {1..50}; do
    if [[ -s "$XDG_RUNTIME_DIR/display" ]]; then break; fi
    sleep 0.1
done
if [[ ! -s "$XDG_RUNTIME_DIR/display" ]]; then
    cat "$XDG_RUNTIME_DIR/xvfb.log" >&2
    exit 1
fi
export DISPLAY=":$(<"$XDG_RUNTIME_DIR/display")"
printf 'prefer-no-csd\n' >"$XDG_RUNTIME_DIR/niri.kdl"
if $command_mode; then
    printf 'hotkey-overlay { skip-at-startup; }\n' >>"$XDG_RUNTIME_DIR/niri.kdl"
    if [[ ${AFLOAT_LAB_SCALE:-} == 1.25 ]]; then
        printf 'output "winit" { scale 1.25; }\n' >>"$XDG_RUNTIME_DIR/niri.kdl"
    fi
    if [[ ${AFLOAT_LAB_BIND:-} == 1 && ${AFLOAT_NATIVE:-} =~ ^/[a-zA-Z0-9_./-]+$ ]]; then
        printf 'binds { Super+Space { spawn "%s" "toggle"; }; }\n' "$AFLOAT_NATIVE" >>"$XDG_RUNTIME_DIR/niri.kdl"
    fi
fi
setsid niri -c "$XDG_RUNTIME_DIR/niri.kdl" >"$XDG_RUNTIME_DIR/niri.log" 2>&1 &
niri_pid=$!

for _ in {1..80}; do
    for socket in "$XDG_RUNTIME_DIR"/wayland-*; do
        if [[ -S $socket ]]; then
            export WAYLAND_DISPLAY=${socket##*/}
            break 2
        fi
    done
    sleep 0.1
done
if [[ -z ${WAYLAND_DISPLAY:-} ]]; then
    cat "$XDG_RUNTIME_DIR/niri.log" >&2
    exit 1
fi

if [[ -n $helper ]]; then
    if [[ -z ${DBUS_SESSION_BUS_ADDRESS:-} ]]; then
        printf 'fixture mode requires a private session bus; wrap with dbus-run-session\\n' >&2
        exit 2
    fi
    # A fixture helper runs inside this private session bus and gets only a
    # private rendezvous path. A private bus name lets probe QML access its
    # StatusNotifierItem fixture without depending on the user's session bus.
    export AFLOAT_PROBE_RENDEZVOUS="$XDG_RUNTIME_DIR/fixture-ready"
    setsid /usr/bin/python3 "$helper" "$AFLOAT_PROBE_RENDEZVOUS" "$XDG_RUNTIME_DIR/fixture.log" &
    helper_pid=$!
    fixture_ready="$XDG_RUNTIME_DIR/fixture-ready"
    for _ in {1..100}; do
        [[ -s $fixture_ready ]] && break
        if ! kill -0 "$helper_pid" 2>/dev/null; then
            printf 'session fixture exited before publishing its rendezvous\\n' >&2
            exit 1
        fi
        sleep 0.05
    done
    if [[ ! -s $fixture_ready ]]; then
        printf 'fixture readiness timed out; log: %s/fixture.log\\n' "$XDG_RUNTIME_DIR" >&2
        exit 1
    fi
fi

cd "$repo"
if $command_mode; then
    env -u NIRI_SOCKET QT_QPA_PLATFORM=wayland "$@"
    exit
fi
set +e
env -u NIRI_SOCKET QT_QPA_PLATFORM=wayland \
    timeout "${AFLOAT_PROBE_TIMEOUT:-30}" qs -p "$probe" >"$log" 2>&1
status=$?
set -e
if (( status != 0 )); then
    printf 'isolated Niri probe exited %s; log: %s\n' "$status" "$log" >&2
    tail -80 "$log" >&2 || true
fi
exit "$status"
