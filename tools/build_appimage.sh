#!/usr/bin/env bash
# Builds unidaw as an AppImage for Linux x86_64 (docs/appimage.md).
#
#   bash tools/build_appimage.sh [<output-folder>]      (default dawd/build/appimage)
#
# - builds unidaw on the older base Ubuntu 22.04 (glibc 2.35, g++-12;
#   tools/buildroot.sh) in the build folder dawd/build-ubuntu-22.04, so that
#   the AppImage also starts on older distributions. UNIDAW_HOST_BUILD=1
#   builds on this machine in dawd/build instead (like tests/run.sh) —
#   then the AppImage needs the glibc of this machine.
#   JOBS=4 compilers, more eats the memory. ONNX Runtime and Rubberband
#   must be present (tools/fetch_ml.sh), otherwise the release lacks ML ops
#   and timestretch
# - AppDir: binary, libraries except glibc and alsa-lib, resources from
#   the Git state (HEAD, without the Diva catalog), license texts; no models
#   (`<AppImage> fetch-models` downloads them)
# - AppImage = runtime (AppImage type2-runtime, pinned with SHA-256) +
#   SquashFS (mksquashfs, package squashfs-tools)
# UNIDAW_SOURCE_URL: location of the source code for this version (AGPLv3),
# ends up in usr/share/doc/unidaw/SOURCE.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="$(mkdir -p "${1:-$ROOT/dawd/build/appimage}" && cd "${1:-$ROOT/dawd/build/appimage}" && pwd)"

# on the older base: start this script there once more (source tree,
# Git folder and output at the same paths)
if [ "${UNIDAW_HOST_BUILD:-0}" != 1 ] && [ -z "${UNIDAW_IN_BUILDROOT:-}" ]; then
    binds=(--bind "$ROOT" --bind "$OUT")
    common="$(git -C "$ROOT" rev-parse --path-format=absolute --git-common-dir)"
    case "$common" in "$ROOT"/*) ;; *) binds+=(--bind "$common") ;; esac
    exec bash "$ROOT/tools/buildroot.sh" exec build "${binds[@]}" -- \
        /usr/bin/env UNIDAW_IN_BUILDROOT=1 CC=gcc-12 CXX=g++-12 JOBS="${JOBS:-4}" \
        UNIDAW_SOURCE_URL="${UNIDAW_SOURCE_URL:-}" /bin/bash "$ROOT/tools/build_appimage.sh" "$OUT"
fi
if [ -n "${UNIDAW_IN_BUILDROOT:-}" ]; then
    BUILD="$ROOT/dawd/build-ubuntu-22.04"
else
    BUILD="$ROOT/dawd/build"
fi
BIN="$BUILD/unidaw_artefacts/Release/unidaw"
APPDIR="$OUT/AppDir"
ORT_DIR="$ROOT/dawd/third_party/onnxruntime-linux-x64-1.31.0"
RB_DIR="$ROOT/dawd/third_party/rubberband"
LINK_DIR="$ROOT/dawd/third_party/ableton-link"

RUNTIME_VERSION=20251108
RUNTIME_SHA256=2fca8b443c92510f1483a883f60061ad09b46b978b2631c807cd873a47ec260d
RUNTIME_DIR="$ROOT/dawd/third_party/appimage-runtime-$RUNTIME_VERSION"
RUNTIME_URL="https://github.com/AppImage/type2-runtime/releases/download/$RUNTIME_VERSION/runtime-x86_64"
RUNTIME_LICENSE_URL="https://raw.githubusercontent.com/AppImage/type2-runtime/$RUNTIME_VERSION/LICENSE"

die () { echo "build_appimage: $*" >&2; exit 1; }

[ "$(uname -m)" = x86_64 ] || die "only x86_64"
command -v mksquashfs >/dev/null || die "mksquashfs missing (package squashfs-tools)"
[ -f "$ORT_DIR/lib/libonnxruntime.so" ] || die "ONNX Runtime missing — run tools/fetch_ml.sh"
[ -f "$RB_DIR/single/RubberBandSingle.cpp" ] || die "Rubberband missing — run tools/fetch_ml.sh"
[ -f "$LINK_DIR/include/ableton/Link.hpp" ] || die "Ableton Link missing — run tools/fetch_ml.sh"

# 1. build unidaw
if [ ! -f "$BUILD/CMakeCache.txt" ]; then
    cmake -S "$ROOT/dawd" -B "$BUILD" -DCMAKE_BUILD_TYPE=Release
fi
grep -q '^CMAKE_BUILD_TYPE:STRING=Release$' "$BUILD/CMakeCache.txt" || die "$BUILD is not a Release build"
cmake --build "$BUILD" -j"${JOBS:-4}"
# both components must be in the binary (if they were missing at configure,
# CMake builds without them): reconfigure with cmake -S dawd -B dawd/build
readelf -d "$BIN" | grep -q 'libonnxruntime' || die "unidaw was built without ONNX Runtime — reconfigure $BUILD"
grep -q -a 'RubberBand' "$BIN" || die "unidaw was built without Rubberband — reconfigure $BUILD"

VERSION="$(sed -n 's/^project(unidaw VERSION \([0-9.]*\).*/\1/p' "$ROOT/dawd/CMakeLists.txt")"
[ -n "$VERSION" ] || die "no version in dawd/CMakeLists.txt"
COMMIT="$(git -C "$ROOT" rev-parse --short=12 HEAD)"
DIRTY=""
git -C "$ROOT" diff --quiet HEAD -- dawd/source dawd/launcher dawd/appimage dawd/ui dawd/kits dawd/plugin-profiles dawd/test-projects dawd/guides dawd/views dawd/device-views recipes mcp/unidaw_mcp.py \
    || DIRTY=" (with uncommitted changes)"

# 2. download the runtime (once, pinned)
if [ ! -s "$RUNTIME_DIR/runtime-x86_64" ]; then
    mkdir -p "$RUNTIME_DIR"
    curl -fsSL -o "$RUNTIME_DIR/runtime-x86_64.part" "$RUNTIME_URL"
    echo "$RUNTIME_SHA256  $RUNTIME_DIR/runtime-x86_64.part" | sha256sum -c --quiet - \
        || { rm -f "$RUNTIME_DIR/runtime-x86_64.part"; die "AppImage runtime: SHA-256 does not match"; }
    mv "$RUNTIME_DIR/runtime-x86_64.part" "$RUNTIME_DIR/runtime-x86_64"
fi
[ -s "$RUNTIME_DIR/LICENSE" ] || curl -fsSL -o "$RUNTIME_DIR/LICENSE" "$RUNTIME_LICENSE_URL"

# 3. AppDir
rm -rf "$APPDIR"
mkdir -p "$APPDIR/usr/bin" "$APPDIR/usr/lib" "$APPDIR/usr/share/unidaw" "$APPDIR/usr/share/doc/unidaw/licenses"
install -m 755 "$BIN" "$APPDIR/usr/bin/unidaw"
# the run path of the build folder (ONNX Runtime) goes: unidaw-exec sets the
# library path
echo 'file(RPATH_REMOVE FILE "${BIN}")' > "$OUT/rpath.cmake"
cmake -DBIN="$APPDIR/usr/bin/unidaw" -P "$OUT/rpath.cmake"
rm -f "$OUT/rpath.cmake"
install -m 755 "$ROOT/dawd/launcher/unidaw-start" "$ROOT/dawd/launcher/unidaw-fetch-models" "$APPDIR/usr/bin/"
install -m 644 "$ROOT/dawd/launcher/scnet.onnx.gz" "$ROOT/dawd/launcher/mega53.onnx.gz" "$APPDIR/usr/share/unidaw/"    # graphs for fetch-models
install -m 755 "$ROOT/dawd/appimage/unidaw-exec" "$APPDIR/usr/lib/unidaw-exec"
install -m 755 "$ROOT/dawd/appimage/AppRun" "$APPDIR/AppRun"
install -m 644 "$ROOT/dawd/appimage/unidaw.desktop" "$ROOT/dawd/appimage/unidaw.svg" "$APPDIR/"
ln -s unidaw.svg "$APPDIR/.DirIcon"
echo "$VERSION" > "$APPDIR/usr/share/unidaw/VERSION"

# Resources from the Git state: only versioned files (no
# preview.wav, no leftovers from runs). The Diva preset catalog stays out
# (docs/decisions/2026-11-18-oeffentlicher-stand-ohne-historie.md). The MCP
# server is the one the agent chat starts (share/unidaw/mcp).
git -C "$ROOT" archive --format=tar HEAD -- dawd/ui dawd/kits dawd/plugin-profiles dawd/test-projects dawd/guides dawd/views dawd/device-views recipes mcp/unidaw_mcp.py \
    ':(exclude)dawd/plugin-profiles/vst3-357abb5a-presets.json' ':(exclude)dawd/plugin-profiles/vst3-357abb5a-sounds.json' ':(exclude)dawd/kits/*.py' \
    | tar -x -C "$APPDIR/usr/share/unidaw"
mv "$APPDIR/usr/share/unidaw/dawd/"* "$APPDIR/usr/share/unidaw/"
rmdir "$APPDIR/usr/share/unidaw/dawd"

# Libraries: everything unidaw and ONNX Runtime load, except glibc (must
# come from the system) and alsa-lib (must match the ALSA plugins and the
# configuration of the system, e.g. pipewire-alsa)
declare -A lib_pkgs=()
while read -r name path; do
    case "$name" in
        linux-vdso*|ld-linux*|libc.so.*|libm.so.*|libdl.so.*|librt.so.*|libpthread.so.*|libasound.so.*) continue ;;
    esac
    [ -f "$path" ] || die "library $name not found ($path)"
    cp -L "$path" "$APPDIR/usr/lib/$name"
    if pkg="$(dpkg -S "$(readlink -f "$path")" 2>/dev/null | head -1 | cut -d: -f1)" && [ -n "$pkg" ]; then
        lib_pkgs[$pkg]=1
    fi
done < <(LD_LIBRARY_PATH="$ORT_DIR/lib" ldd "$BIN" | awk '$2 == "=>" && $3 ~ /^\// { print $1, $3 }')
[ -f "$APPDIR/usr/lib/libonnxruntime.so.1" ] || die "libonnxruntime.so.1 not bundled"
# C++ runtime in its own folder: unidaw-exec only uses it if the system's
# is older (newer plugins need the newer libstdc++)
mkdir -p "$APPDIR/usr/lib/cxx"
mv "$APPDIR/usr/lib/libstdc++.so.6" "$APPDIR/usr/lib/libgcc_s.so.1" "$APPDIR/usr/lib/cxx/"

# 4. Licenses (docs/lizenzen-agpl.md, duties for publishing)
DOC="$APPDIR/usr/share/doc/unidaw"
LIC="$DOC/licenses"
install -m 644 "$ROOT/LICENSE" "$ROOT/THIRD_PARTY_LICENSES.md" "$DOC/"
copy_license () {   # copy_license <path relative to the source tree>
    [ -f "$ROOT/$1" ] || die "license text missing: $1"
    mkdir -p "$LIC/$(dirname "$1")"
    cp "$ROOT/$1" "$LIC/$1"
}
J=tracktion_engine/modules/juce/modules
T=tracktion_engine/modules
for f in \
    tracktion_engine/LICENSE.md \
    tracktion_engine/modules/juce/LICENSE.md \
    "$J/juce_audio_processors_headless/format_types/VST3_SDK/LICENSE.txt" \
    "$J/juce_audio_processors_headless/format_types/LV2_SDK/lv2/COPYING" \
    "$J/juce_audio_processors_headless/format_types/pslextensions/ipslcontextinfo.h" \
    "$J/juce_audio_formats/codecs/flac/Flac Licence.txt" \
    "$J/juce_audio_formats/codecs/oggvorbis/Ogg Vorbis Licence.txt" \
    "$J/juce_core/zip/zlib/README" \
    "$J/juce_graphics/image_formats/pnglib/LICENSE" \
    "$J/juce_graphics/image_formats/jpglib/README" \
    "$J/juce_graphics/fonts/harfbuzz/COPYING" \
    "$J/juce_graphics/unicode/sheenbidi/LICENSE" \
    "$T/3rd_party/choc/LICENSE.md" \
    "$T/3rd_party/crill/LICENSE.txt" \
    "$T/3rd_party/doctest/doctest.h" \
    "$T/3rd_party/expected/expected.hpp" \
    "$T/3rd_party/libsamplerate/samplerate.h" \
    "$T/3rd_party/magic_enum/magic_enum.hpp" \
    "$T/3rd_party/rigtorp/MPMCQueue.h" \
    "$T/3rd_party/rpmalloc/rpmalloc.c" \
    "$T/tracktion_graph/3rd_party/farbot/LICENSE" \
    "$T/tracktion_graph/3rd_party/concurrentqueue.h" \
    "$T/tracktion_graph/3rd_party/lightweightsemaphore.h" \
    dawd/vendor/ARA_SDK/ARA_API/LICENSE.txt \
    dawd/vendor/ARA_SDK/ARA_Library/LICENSE.txt \
    dawd/third_party/rubberband/COPYING \
    dawd/third_party/ableton-link/LICENSE.md \
    dawd/third_party/ableton-link/GNU-GPL-v2.0.md \
    dawd/third_party/ableton-link/modules/asio-standalone/LICENSE_1_0.txt \
    dawd/third_party/onnxruntime-linux-x64-1.31.0/LICENSE \
    dawd/third_party/onnxruntime-linux-x64-1.31.0/ThirdPartyNotices.txt \
    dawd/ui/vendor/webawesome/LICENSE.md; do
    copy_license "$f"
done
# Airwindows: the files in the engine tree carry no license; the text from
# the upstream repo is in the repo (docs/lizenzen-agpl.md)
copy_license dawd/appimage/licenses/airwindows-LICENSE
copy_license dawd/appimage/licenses/mega53-graph-LICENSE
copy_license dawd/appimage/licenses/scnet-graph-LICENSE
mkdir -p "$LIC/appimage-runtime"
cp "$RUNTIME_DIR/LICENSE" "$LIC/appimage-runtime/LICENSE"
cat > "$LIC/appimage-runtime/SOURCE" <<EOF
AppImage type2-runtime $RUNTIME_VERSION (the executable part of this AppImage)
Source: https://github.com/AppImage/type2-runtime/tree/$RUNTIME_VERSION
Statically linked: musl libc (MIT), libfuse 3 (LGPL-2.1), squashfuse (BSD-2-Clause);
build scripts with the exact versions are in the source above.
EOF
mkdir -p "$LIC/system"
for pkg in "${!lib_pkgs[@]}"; do
    [ -f "/usr/share/doc/$pkg/copyright" ] && cp "/usr/share/doc/$pkg/copyright" "$LIC/system/$pkg.copyright"
done

cat > "$DOC/SOURCE" <<EOF
unidaw $VERSION, commit $COMMIT$DIRTY
Source code: ${UNIDAW_SOURCE_URL:-comes with the release this AppImage was published in}
EOF
cat > "$DOC/LICENSE-NOTICE" <<'EOF'
unidaw is free software: you can redistribute it and/or modify it under the
terms of the GNU Affero General Public License, version 3 (AGPL-3.0-only).
It comes with ABSOLUTELY NO WARRANTY. Full text: LICENSE.
Third-party components and their licenses: THIRD_PARTY_LICENSES.md and the
folder licenses/ (license texts; system/ holds the Debian/Ubuntu copyright
files of the bundled libraries). unidaw ships no ML models; fetch-models
downloads them from their source and names their licenses.
EOF

# no path of the build machine in what ships
if hits="$(grep -rlaF "$ROOT/" "$APPDIR")"; then
    die "path of the build folder ($ROOT/) in: $hits"
fi
if grep -qaF "/home/" "$APPDIR/usr/bin/unidaw"; then
    die "path under /home/ in the binary (strings $APPDIR/usr/bin/unidaw)"
fi

# 5. AppImage
FILE="$OUT/unidaw-$VERSION-x86_64.AppImage"
rm -f "$OUT/payload.squashfs" "$FILE"
mksquashfs "$APPDIR" "$OUT/payload.squashfs" -root-owned -noappend -comp zstd -quiet -no-progress
cat "$RUNTIME_DIR/runtime-x86_64" "$OUT/payload.squashfs" > "$FILE"
chmod 755 "$FILE"
rm -f "$OUT/payload.squashfs"
( cd "$OUT" && sha256sum "$(basename "$FILE")" > "$(basename "$FILE").sha256" )

[ -n "${UNIDAW_SOURCE_URL:-}" ] || echo "build_appimage: note — UNIDAW_SOURCE_URL not set, SOURCE names no URL" >&2
echo "ok: $FILE ($(du -h "$FILE" | cut -f1)), needs glibc $(objdump -T "$BIN" | grep -o 'GLIBC_[0-9.]*' | sort -uV | tail -1 | cut -d_ -f2)+"
