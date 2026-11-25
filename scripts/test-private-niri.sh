#!/usr/bin/env bash
# Verify that a nested Niri can use the disposable D-Bus session policy.
set -euo pipefail
if [[ $# -ne 1 ]]; then echo "usage: $0 <niri-binary>" >&2; exit 2; fi
skill_dir=$(cd -- "$(dirname -- "$0")/.." && pwd)
repo=${AFLOAT_REPO_ROOT:-$PWD}
if [[ ! -d $repo/modules ]]; then
    printf 'AFLOAT_REPO_ROOT must name an Afloat worktree\\n' >&2
    exit 2
fi
script="$(dirname -- "$0")/.private-niri-smoke-$$.sh"
cat >"$script" <<'EOF'
#!/usr/bin/env bash
set -euo pipefail
runtime=$(mktemp -d /tmp/afloat-niri-bus.XXXXXX)
xpid= npid=
cleanup() { for p in "$npid" "$xpid"; do [[ -z $p ]] || { pkill -TERM -P "$p" 2>/dev/null || true; kill -TERM -- "-$p" 2>/dev/null || kill "$p" 2>/dev/null || true; wait "$p" 2>/dev/null || true; }; done; }
trap cleanup EXIT
export XDG_RUNTIME_DIR=$runtime WAYLAND_DISPLAY= DISPLAY=
mkdir -p "$runtime"
Xvfb -displayfd 3 -screen 0 1280x720x24 -nolisten tcp 3>"$runtime/display" >"$runtime/xvfb.log" 2>&1 & xpid=$!
for i in {1..30}; do [[ -s $runtime/display ]] && break; sleep .1; done
[[ -s $runtime/display ]] || { cat "$runtime/xvfb.log"; exit 1; }
export DISPLAY=":$(<"$runtime/display")"
printf 'prefer-no-csd\n' >"$runtime/niri.kdl"
setsid "$1" -c "$runtime/niri.kdl" >"$runtime/niri.log" 2>&1 & npid=$!
for i in {1..60}; do
    for socket in "$runtime"/wayland-*; do
        if [[ -S $socket ]]; then export WAYLAND_DISPLAY=${socket##*/}; break 2; fi
    done
    sleep .1
done
[[ -n ${WAYLAND_DISPLAY:-} ]] || { cat "$runtime/niri.log"; exit 1; }
"$1" msg outputs >/dev/null
echo PRIVATE_NIRI_DBUS_OK
EOF
chmod 700 "$script"
trap 'rm -f -- "$script"' EXIT
AFLOAT_REPO_ROOT="$repo" dbus-run-session \
    --config-file "$(dirname -- "$0")/private-session-bus.xml" -- "$script" "$(command -v "$1")"
