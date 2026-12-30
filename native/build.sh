#!/usr/bin/env bash
set -euo pipefail

# Keep Noctalia, generated protocols and objects outside both source trees.
src=$(cd "$(dirname "$0")" && pwd)
upstream=$(realpath "${1:?usage: build.sh /path/to/noctalia-v5.7.0 /path/to/build-stage}")
stage=$(realpath -m "${2:?specify a separate build stage}")
[[ $(git -C "$upstream" rev-parse HEAD) == e0a4374110154eda3c0d012f70a4e375f0f33a27 ]] ||
  { echo 'Expected Noctalia v5.7.0' >&2; exit 1; }
mkdir -p "$stage"
cd "$stage"
link_source() {
  if [[ ! -e "$2" && ! -L "$2" ]]; then
    ln -s "$1" "$2"
  elif [[ ! "$1" -ef "$2" ]]; then
    echo "Refusing to overwrite $stage/$2; use a fresh build stage" >&2
    exit 1
  fi
}
link_source "$src/meson.build" meson.build
link_source "$src" src
link_source "$src/.." afloat
python3 "$src/stage_ui.py" "$upstream"
link_source "$upstream/protocols/wlr-layer-shell-unstable-v1.xml" wlr-layer-shell-unstable-v1.xml
link_source "$upstream/protocols/wlr-screencopy-unstable-v1.xml" wlr-screencopy-unstable-v1.xml
link_source "$src/ext-session-lock-v1.xml" ext-session-lock-v1.xml
meson setup build
# Match the unpacked release layout for development without embedding paths.
link_source "$src/../modules" build/modules
link_source "$src/../scripts" build/scripts
link_source "$src/../Assets" build/Assets
link_source "$upstream/lib/assets" build/noctalia-assets
meson compile -C build -j "${JOBS:-4}"
