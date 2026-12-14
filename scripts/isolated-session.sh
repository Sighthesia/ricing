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
exec dbus-run-session --config-file="$config" -- "$@"
