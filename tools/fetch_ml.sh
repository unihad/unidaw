#!/usr/bin/env bash
# Downloads the external components for dawd (not in the repo): ONNX Runtime
# (MIT), Rubberband (GPL) and Ableton Link (GPL) to dawd/third_party/, the models to dawd/models/.
# Then rebuild dawd (bash tests/run.sh) — CMake finds them and enables
# the ML ops (audioToMidi, separateStems, findSamples by sound) and the
# timestretcher.
# Idempotent.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
ORT_VERSION=1.31.0
ORT_DIR="$ROOT/dawd/third_party/onnxruntime-linux-x64-$ORT_VERSION"
MODELS="$ROOT/dawd/models"
mkdir -p "$ROOT/dawd/third_party" "$MODELS"

if [ ! -f "$ORT_DIR/lib/libonnxruntime.so" ]; then
    echo "ONNX Runtime $ORT_VERSION …"
    curl -fsSL "https://github.com/microsoft/onnxruntime/releases/download/v$ORT_VERSION/onnxruntime-linux-x64-$ORT_VERSION.tgz" \
        | tar -xz -C "$ROOT/dawd/third_party"
fi

# Models (basic-pitch, SCNet, CLAP): the same script that
# users of the AppImage call — sources, licenses and checksums are there.
# MEGA53=1 also gets MVSep Mega 53 (53 instrument classes, 1.4 GB) for
# separateStems {stems: 6} and {stems: 53}, describeLayers, compareSeparated
# and compareClasses
bash "$ROOT/dawd/launcher/unidaw-fetch-models" $([ "${MEGA53:-0}" = 1 ] && echo --mega53) "$MODELS"

# Rubberband (Breakfast Quay, GPL — closed-source distribution needs a
# commercial license): timestretch/pitch for audio clips; the engine builds
# the single-file variant along with it if the sources are here
RB_VERSION=v4.0.0
if [ ! -f "$ROOT/dawd/third_party/rubberband/single/RubberBandSingle.cpp" ]; then
    echo "Rubberband $RB_VERSION …"
    rm -rf "$ROOT/dawd/third_party/rubberband"
    git clone -q --depth 1 --branch "$RB_VERSION" https://github.com/breakfastquay/rubberband.git "$ROOT/dawd/third_party/rubberband"
fi

# Ableton Link (GPL-2.0-or-later) with standalone Asio (BSL-1.0): header only,
# source/Link.cpp includes it if it is here
LINK_VERSION=Link-4.1.1
if [ ! -f "$ROOT/dawd/third_party/ableton-link/modules/asio-standalone/asio/include/asio.hpp" ]; then
    echo "Ableton $LINK_VERSION …"
    rm -rf "$ROOT/dawd/third_party/ableton-link"
    git clone -q --depth 1 --branch "$LINK_VERSION" --recurse-submodules --shallow-submodules \
        https://github.com/Ableton/link.git "$ROOT/dawd/third_party/ableton-link"
fi

echo "ok: $ORT_DIR, $MODELS, rubberband, ableton-link"
