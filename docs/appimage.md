# AppImage for Linux

The first public version of unidaw ships as an AppImage in the GitHub
release.

## Building

```bash
bash tools/fetch_ml.sh                 # once: ONNX Runtime, Rubberband (and models for the suite)
UNIDAW_SOURCE_URL=<repo URL with tag> bash tools/build_appimage.sh
```

Result: `dawd/build/appimage/unidaw-<version>-x86_64.AppImage` and
`.sha256` next to it. Version from `project(unidaw VERSION …)` in
`dawd/CMakeLists.txt`.

What the script does:

- builds unidaw on the older base Ubuntu 22.04 (glibc 2.35, g++-12), in
  the build folder `dawd/build-ubuntu-22.04` — see "Older base".
  `UNIDAW_HOST_BUILD=1` builds on this machine instead, in `dawd/build`
  (faster, but only for systems with the same glibc or newer).
  `-j4`, `JOBS=` changes that; more compilers blow the memory. Without
  ONNX Runtime or Rubberband in the binary it aborts — the release is
  meant to have ML ops and timestretch.
- creates the AppDir:
  - `AppRun` (`dawd/appimage/AppRun`) — entry point, see below
  - `usr/bin/dawd`, `unidaw-start`, `unidaw-fetch-models`
  - `usr/lib/` — all libraries that unidaw and ONNX Runtime load, except
    glibc (must come from the system) and alsa-lib (must match the ALSA
    configuration and the ALSA plugins of the system, e.g.
    pipewire-alsa). `usr/lib/unidaw-exec` sets `LD_LIBRARY_PATH` only for
    unidaw, not for the browser that the starter opens.
  - `usr/lib/cxx/` — libstdc++ and libgcc_s of the older base.
    `unidaw-exec` uses them only if the libstdc++ of the system is not
    newer (highest `GLIBCXX_3.4.N` compared). Reason: plugins built on a
    newer system need its libstdc++ — Dexed, sfizz and TestGain on the
    build machine (Ubuntu 26.04) require `GLIBCXX_3.4.32`, the libstdc++
    of 22.04 has 3.4.30.
  - `usr/share/unidaw/` — UI, kits, plugin profiles, recipes from the git
    state (`git archive HEAD`, no unversioned files), without the Diva
    preset catalog
    ([decision](decisions/2026-11-18-oeffentlicher-stand-ohne-historie.md)).
    unidaw finds them via `<bin>/../share/unidaw/`
    (`dawd/source/Resources.h`). Also `scnet.onnx.gz` and
    `mega53.onnx.gz`, graphs without weights that `fetch-models` (the second
    with `--mega53`) unpacks beside the downloaded files
    ([decision](decisions/2026-12-27-mega53-weights-from-the-author.md)).
  - `usr/share/doc/unidaw/` — `LICENSE`, `THIRD_PARTY_LICENSES.md`,
    `SOURCE` (version, commit, `UNIDAW_SOURCE_URL`), `LICENSE-NOTICE`,
    `licenses/` with the license texts of the building blocks (paths as in
    the source tree; `system/` = copyright files of the Ubuntu packages of
    the bundled libraries; `appimage-runtime/`).
- no path of the build machine in the binary: source paths are relative
  to the repo root (`-ffile-prefix-map` in `dawd/CMakeLists.txt`, with
  ccache its `base_dir`), the run path to ONNX Runtime is removed from the
  copy; the script stops if one is left, `check_appimage.sh` checks it
- no models (`docs/lizenzen-agpl.md`): the user downloads them with
  `fetch-models` to `~/.local/share/unidaw/models`.
- AppImage = AppImage type2-runtime (release `20251108`, SHA-256 in the
  script, afterwards stored in `dawd/third_party/appimage-runtime-*`) +
  SquashFS (`mksquashfs`, zstd). No appimagetool needed.

## Older base

`tools/buildroot.sh` creates Ubuntu 22.04 as a folder — without sudo,
without podman/docker: the official `ubuntu-base` archive (22.04.5,
SHA-256 in the script), in it `apt-get` as root in its own user namespace
of bubblewrap. Stored in `~/.cache/dawd-buildroot/` (`UNIDAW_BUILDROOT=`
changes that):

- `ubuntu-22.04-build` (~0.8 GB): g++-12, CMake 3.22, headers for JUCE
  (ALSA, JACK, X11, Freetype), git, mksquashfs. `build_appimage.sh` starts
  itself once more inside it; source tree, git folder and output are at
  the same paths.
- `ubuntu-22.04-run` (~0.1 GB): only python3, curl, libasound2 — the check
  on the older base (below).

A second run changes nothing as long as the package list in the script
stays the same. Why this way: podman/docker are not installed (would need
sudo), the CI runner also needs a container service for foreign images;
bubblewrap is there (also for `check_appimage.sh`). Why 22.04: g++-12
builds C++20 and JUCE 8, CMake 3.22 is exactly the minimum of unidaw and
JUCE; glibc 2.35 covers Ubuntu 22.04 and every distribution with glibc
2.35 or newer. ONNX Runtime 1.31 itself needs only glibc 2.28.

## Using

```bash
./unidaw-0.5.0-x86_64.AppImage                     # starter: unidaw + UI in the browser, Ctrl+C quits
./unidaw-0.5.0-x86_64.AppImage --port 7401 --no-open -- --no-audio
./unidaw-0.5.0-x86_64.AppImage unidaw --port 7400    # the daemon only (server, MCP)
./unidaw-0.5.0-x86_64.AppImage fetch-models        # download models (~0.8 GB), with licenses
./unidaw-0.5.0-x86_64.AppImage fetch-models --mega53  # also the model for six stems (1.4 GB more)
./unidaw-0.5.0-x86_64.AppImage licenses            # license, commit, source code
```

The file system of the AppImage exists only while the starter runs. That
is why `AppRun` starts unidaw in the foreground (`unidaw-start
--foreground`); if a unidaw already runs on the port, it only opens the
UI. Without FUSE: `APPIMAGE_EXTRACT_AND_RUN=1` or
`--appimage-extract-and-run`.

`unidaw-fetch-models` lives in `dawd/launcher/`; `tools/fetch_ml.sh` calls
it with `dawd/models`. It names every model with license and source and
checks every file by SHA-256 (state of the license check 2026-11-19).

## Checking

```bash
bash tests/check_appimage.sh [<AppImage>]
```

Runs in an environment made of bubblewrap: only `/usr` and `/etc` of the
system (read only), empty home and `/tmp`, own network and own PIDs, no
audio device, no source folder. Checked: help and licenses, UI including
vendor files, kits/plugin profiles/recipes from the AppImage, models
searched in the user folder (error names `fetch-models`), render with
4OSC audible, every bundled library comes from the AppImage (what alsa-lib
and JACK load later by dlopen, e.g. PipeWire, comes from the system),
libstdc++ from the system if it is newer, otherwise from the AppImage,
Ctrl+C quits unidaw. With FUSE on the system, `--help` runs beforehand in
mount mode.

With `UNIDAW_CHECK_BASE=ubuntu-22.04` the same check runs with `/usr` and
`/etc` of the slim older base (`tools/buildroot.sh run`) instead of those
of this machine: that is the start on Ubuntu 22.04 itself.

Not part of `tests/run.sh` (building takes long, downloads the runtime).

## Limits

- **glibc:** the binary needs glibc 2.35 or newer (the script names the
  version at the end). Systems with an older glibc do not start the
  AppImage. With `UNIDAW_HOST_BUILD=1` the glibc of the build machine
  applies (Ubuntu 26.04: 2.43).
- Checked is the start on Ubuntu 22.04 (slim base) and on the build
  machine; other distributions (Fedora, Arch, Debian) are not checked by
  the suite.
- The starter needs `curl` from the system (check whether unidaw
  answers).
- Recipes with status "checked" are stored by unidaw in
  `usr/share/unidaw/recipes` — read only in the AppImage, saving fails
  there. Drafts (`<config>/recipes/`) work.
