#!/usr/bin/env bash
# Build the in-process beat tracker plugin (Afloat.Beat).
#
# Why a script and why the output lives in the tree:
#
#   Quickshell uses the config folder as a QML import path, so a module the shell
#   can `import` has to sit at <config>/Afloat/Beat/. The build itself happens
#   outside the repository - only the five files Qt's QML module layout needs end
#   up there, and .gitignore keeps them out of git. Nothing breaks when the
#   module is absent: SpectrumService loads it through a Loader and falls back to
#   scripts/beat_tracker_bridge.py.
#
#   Requires aubio and libpipewire development files (aubio, pipewire on Arch).

set -euo pipefail

REPO_DIR="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"
BUILD_DIR="${AFLOAT_BEAT_BUILD_DIR:-/tmp/afloat-beat-build}"

cmake -S "$REPO_DIR/plugin" -B "$BUILD_DIR" -DCMAKE_BUILD_TYPE=Release
cmake --build "$BUILD_DIR" -j "$(nproc)"

echo
echo "installed:"
ls -l "$REPO_DIR/Afloat/Beat/"

# Qt only finds the module if the config folder is on its import path.
if [ "${QML_IMPORT_PATH:-}" != "$REPO_DIR" ]; then
    echo
    echo "note: QML_IMPORT_PATH does not contain $REPO_DIR - the shell will fall"
    echo "      back to scripts/beat_tracker_bridge.py until it does."
fi
