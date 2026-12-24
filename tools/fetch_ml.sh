#!/usr/bin/env bash
# Downloads the external components for dawd (not in the repo): ONNX Runtime
# (MIT) and Rubberband (GPL) to dawd/third_party/, the models to dawd/models/.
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

# Models (basic-pitch, HT-Demucs 4/6 stems, CLAP): the same script that
# users of the AppImage call — sources, licenses and checksums are there
bash "$ROOT/dawd/launcher/unidaw-fetch-models" "$MODELS"

# MVSep Mega 53 (ZFTurbo, BS-RoFormer, 53 instrument classes) for
# separateStems {stems: 53} and compareClasses — only with MEGA53=1. License:
# weights MIT according to the author (issue #245, 2026-09-25), no guarantee
# for the training data (unknown) — clarify before distribution. There is no
# ready ONNX export: download checkpoint (~1.4 GB), config and MSST code (MIT,
# commit 6fdad13), then tools/export_mega53.py — needs Python (PYTHON=...)
# with the packages in tools/export_mega53_requirements.txt, ~8 GB RAM;
# result mega53.onnx + mega53.onnx.data (~2.8 GB). A successful export
# deletes the checkpoint: tools/worktree_setup.sh copies dawd/third_party
# into every new worktree. After a failed one it stays for the next try.
if [ "${MEGA53:-0}" = 1 ] && [ ! -s "$MODELS/mega53.onnx" ]; then
    echo "mega53 (Export) …"
    M53="$ROOT/dawd/third_party/mega53"
    REL="https://github.com/ZFTurbo/Music-Source-Separation-Training/releases/download/v1.0.21"
    mkdir -p "$M53"
    [ -s "$M53/mega53.ckpt" ] || { curl -fsSL -o "$M53/mega53.ckpt.part" "$REL/mvsep_mega_model_bs_roformer_53_stems_v1.ckpt" && mv "$M53/mega53.ckpt.part" "$M53/mega53.ckpt"; }
    echo "c62820893bbf86d4e734f966bd142d9157cfc8bb8e79e9d8f9ea553f3ff3519f  $M53/mega53.ckpt" | sha256sum -c --quiet
    [ -s "$M53/mega53.yaml" ] || curl -fsSL -o "$M53/mega53.yaml" "$REL/mvsep_mega_model_bs_roformer_53_stems.yaml"
    if [ ! -d "$M53/msst" ]; then
        git clone -q https://github.com/ZFTurbo/Music-Source-Separation-Training.git "$M53/msst"
        git -C "$M53/msst" checkout -q 6fdad13686bb7e84d029ec66f9dbe76e65c93ebf
    fi
    MSST_DIR="$M53/msst" "${PYTHON:-python3}" -I "$ROOT/tools/export_mega53.py" "$M53/mega53.ckpt" "$M53/mega53.yaml" "$MODELS/mega53.onnx"
    rm -f "$M53/mega53.ckpt"
fi

# Rubberband (Breakfast Quay, GPL — closed-source distribution needs a
# commercial license): timestretch/pitch for audio clips; the engine builds
# the single-file variant along with it if the sources are here
RB_VERSION=v4.0.0
if [ ! -f "$ROOT/dawd/third_party/rubberband/single/RubberBandSingle.cpp" ]; then
    echo "Rubberband $RB_VERSION …"
    rm -rf "$ROOT/dawd/third_party/rubberband"
    git clone -q --depth 1 --branch "$RB_VERSION" https://github.com/breakfastquay/rubberband.git "$ROOT/dawd/third_party/rubberband"
fi

echo "ok: $ORT_DIR, $MODELS, rubberband"
