#!/usr/bin/env bash
# ============================================================================
#  Violin Phase Lighting - one-off setup (macOS / Linux)
#  Clones JUCE (if missing), configures CMake, and builds the vplight GUI app.
#  Re-runnable: safe to run again to reconfigure / rebuild.
#
#  Override the JUCE location with:  JUCE_PATH=/path/to/juce ./setup.sh
# ============================================================================
set -euo pipefail
cd "$(dirname "$0")"

JUCE_PATH="${JUCE_PATH:-$HOME/JUCE}"

command -v git   >/dev/null 2>&1 || { echo "[error] git not found on PATH";   exit 1; }
command -v cmake >/dev/null 2>&1 || { echo "[error] cmake not found on PATH"; exit 1; }

if [ ! -f "$JUCE_PATH/CMakeLists.txt" ]; then
    echo "[setup] Cloning JUCE 8.0.4 to $JUCE_PATH ..."
    git clone --depth 1 --branch 8.0.4 https://github.com/juce-framework/JUCE.git "$JUCE_PATH"
else
    echo "[setup] JUCE found at $JUCE_PATH"
fi

echo "[setup] Configuring ..."
cmake -S . -B build -DCMAKE_BUILD_TYPE=RelWithDebInfo -DVPLIGHT_BUILD_APP=ON -DJUCE_PATH="$JUCE_PATH"

echo "[setup] Building vplight ..."
cmake --build build --config RelWithDebInfo --target vplight -j

echo "[setup] Done. Launch with ./run.sh"
