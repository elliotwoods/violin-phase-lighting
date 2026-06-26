#!/usr/bin/env bash
# ============================================================================
#  Violin Phase Lighting - build & run (macOS / Linux)
#  First use: runs setup.sh (clone JUCE + configure + build).
#  Thereafter: incremental rebuild, then launch the app.
# ============================================================================
set -euo pipefail
cd "$(dirname "$0")"

if [ ! -d build ]; then
    echo "[run] No build/ yet - running first-time setup ..."
    ./setup.sh
else
    echo "[run] Rebuilding (incremental) ..."
    cmake --build build --config RelWithDebInfo --target vplight -j
fi

APP="$(find build -maxdepth 6 -name 'Violin Phase Lighting.app' -type d 2>/dev/null | head -n 1)"
BIN="$(find build -maxdepth 6 -name 'Violin Phase Lighting' -type f -perm -111 2>/dev/null | head -n 1)"

if [ -n "$APP" ]; then
    echo "[run] Launching $APP"
    open "$APP"
elif [ -n "$BIN" ]; then
    echo "[run] Launching $BIN"
    "$BIN" &
else
    echo "[error] built app not found under build/"; exit 1
fi
