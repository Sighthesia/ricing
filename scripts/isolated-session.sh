#!/usr/bin/env bash
# A session bus without automatic activation of services in the live desktop.
set -euo pipefail
if [[ $# -lt 2 ]]; then
    printf 'Usage: %s <runner.sh> <runner-args...>\n' "$0" >&2
    exit 2
fi
script_dir=$(cd -- "$(dirname -- "$0")" && pwd)
config=${AFLOAT_PRIVATE_DBUS_CONFIG:-$script_dir/private-session-bus.xml}
export AFLOAT_PRIVATE_SESSION=1
# Launchers may enter with TERM/INT blocked. Restore them only in the
# disposable subtree so its own cleanup traps and child shutdown work.
exec env --default-signal=INT,TERM dbus-run-session --config-file="$config" -- "$@"
