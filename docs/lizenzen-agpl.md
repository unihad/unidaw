# Licenses of the dependencies for AGPLv3

As of: 2026-11-19 (system libraries, MP3 decoder (stays) and plugin
profiles added; rest 2026-11-18). Check for publishing unidaw as open
source under AGPLv3.
The list for users (English, with paths to the license texts):
`THIRD_PARTY_LICENSES.md`. License text of unidaw: `LICENSE` (AGPLv3, text
from gnu.org).

No legal advice: the check reads the license statements of the sources,
it does not replace a lawyer.

## Result

- **Everything that goes into the binary or next to it is compatible with
  AGPLv3.** No building block demands a commercial license as long as
  unidaw is released under AGPLv3.
- **AGPL-3.0-only, not "or later"**: JUCE says "AGPLv3" without "or later"
  (`tracktion_engine/modules/juce/LICENSE.md`, head of
  `juce_core/juce_core.h`). The whole work with JUCE is therefore under
  AGPLv3. Own code could carry "or later", the whole work cannot.
- **Do not ship models.** `unidaw-fetch-models` downloads the models
  (in the AppImage `fetch-models`, in the repo via `tools/fetch_ml.sh`) from
  the source, with license statement and checksum; the AppImage contains none. Reason: unclear training data
  (Mega 53) and unclear effect of donations on licenses with an
  NC clause. Today none of the downloaded models has an NC license
  (state of the model cards 2026-11-18, checked again 2026-11-19).
- **The MP3 decoder stays.** The license fits (JUCE), but JUCE takes no
  liability for patents. Decided on 2026-11-19: it stays in the
  release (decision
  [2026-11-19-mp3-decoder-bleibt](decisions/2026-11-19-mp3-decoder-bleibt.md)).

## Building blocks in the binary

| Building block | License | With AGPLv3? | Source of the statement |
| --- | --- | --- | --- |
| JUCE 8.0.13 | AGPLv3 / JUCE license | yes, is the base | `tracktion_engine/modules/juce/LICENSE.md` |
| Tracktion Engine (e42d82f) | GPL-3.0-or-later / commercial | yes: GPLv3 § 13 allows the combination with AGPLv3 | `tracktion_engine/LICENSE.md` |
| Rubberband 4.0.0 | GPL-2.0-or-later | yes, taken as GPLv3 | `dawd/third_party/rubberband/COPYING`, `README.md` |
| JUCE parts: VST3 SDK (MIT), LV2 (ISC), FLAC/Ogg Vorbis (BSD), zlib, libpng, jpeglib (IJG), HarfBuzz (Old MIT), SheenBidi (Apache-2.0), pslextensions (public domain) | free | yes | list in `juce/LICENSE.md`, section "Dependencies" |
| Engine parts: CHOC (ISC), crill (BSL-1.0), doctest/magic_enum/MPMCQueue/farbot (MIT), expected (CC0), libsamplerate (BSD-2), moodycamel ConcurrentQueue/LightweightSemaphore (BSD-2, part zlib), rpmalloc (public domain), Airwindows (MIT) | free | yes | head or `LICENSE` per folder under `tracktion_engine/modules/` |

Which JUCE modules unidaw builds: `dawd/build/compile_commands.json` (no
OpenGL, JavaScript or Box2D modules, no ARA, no AU/AAX/ASIO/Oboe).
SoundTouch (LGPL-2.1) and Signalsmith Stretch are switched off in the
engine (`tracktion_engine.h`, `TRACKTION_ENABLE_TIMESTRETCH_*` = 0).

MP3 decoder: unidaw builds it with `JUCE_USE_MP3AUDIOFORMAT=1`
(`dawd/CMakeLists.txt`). It is JUCE code under the same license; the head
of `juce_MP3AudioFormat.cpp` disclaims any liability for patents and
copyrights of third parties and advises checking on your own. It stays in the
release (decision
[2026-11-19-mp3-decoder-bleibt](decisions/2026-11-19-mp3-decoder-bleibt.md)).

Airwindows: the files in the engine tree carry only "Copyright (c) 2016
airwindows, All rights reserved"; the license is in the upstream repo
`github.com/airwindows/airwindows`, file `LICENSE`: MIT, Copyright (c)
2018 Chris Johnson (fetched 2026-11-18).

## System libraries

The binary loads these libraries from the operating system
(`readelf -d` on `dawd/build/unidaw_artefacts/Release/unidaw`; JACK via
`dlopen` in `juce_JackAudio.cpp`). License according to
`/usr/share/doc/<package>/copyright` on Ubuntu 26.04:

| Library | Package | License | With AGPLv3? |
| --- | --- | --- | --- |
| `libasound.so.2` | libasound2t64 | LGPL-2.1+ | yes |
| `libfreetype.so.6` | libfreetype6 | FTL | yes (system library, not in the repo) |
| `libfontconfig.so.1` | libfontconfig1 | free permission in MIT style | yes |
| `libstdc++`, `libgcc_s`, `libatomic` | GCC | GPL-3 with Runtime Library Exception | yes |
| `libjack.so.0` (only if installed) | libjack-jackd2-0 | LGPL-2.1+ | yes |

The AppImage bundles the GCC runtime, FreeType and Fontconfig together with
what they load (Expat, zlib, bzip2, libpng, Brotli — all free, yes);
the copyright files of the packages are put by `tools/build_appimage.sh` into
`usr/share/doc/unidaw/licenses/system/`. alsa-lib, JACK and glibc always come
from the system (`docs/appimage.md`).

The AppImage runtime (type2-runtime 20251108) is MIT and links musl
(MIT), libfuse 3 (LGPL-2.1) and squashfuse (BSD-2) statically. It is passed
on unchanged; license and source (repo and tag with the build scripts)
are in the AppImage under `licenses/appimage-runtime/`.

## Next to the binary

| Building block | License | With AGPLv3? | Duty when shipping |
| --- | --- | --- | --- |
| ONNX Runtime 1.31.0 (`libonnxruntime.so`) | MIT | yes | include `LICENSE` and `ThirdPartyNotices.txt` |
| Web Awesome 3.14.0 (`dawd/ui/vendor/webawesome`) | MIT | yes | include `LICENSE.md` (is in the folder) |
| Drum kit `basic` | own work | yes | — (synthesized, `dawd/kits/make_basic_kit.py`) |

Web Awesome can load icons from Font Awesome from the net
(`fontawesome.com` in some chunks). `flow.html` does not use `wa-icon`;
so nothing is loaded. If an icon is added later, the license of the
Font Awesome icons applies too.

MCP server (`mcp/unidaw_mcp.py`): only the Python standard library, no
third-party packages. `tools/export_mega53.py` needs the packages in
`tools/export_mega53_requirements.txt` (torch, onnx and what the MSST code
imports); it runs only on the developer's machine (`MEGA53=1`). Neither the
script nor the packages go into the AppImage.

Plugin profiles (`dawd/plugin-profiles/`): own measurements on
third-party plugins (parameters, sound values), not parts of the plugins. The
preset catalogs (`*-presets.json`, `*-sounds.json`) carry preset names
of the manufacturers. The Diva catalog stays out of the public state
(decision `docs/decisions/2026-11-18-oeffentlicher-stand-ohne-historie.md`).
The others belong to Surge XT, Dexed, Helm, sfizz and MDA (free according to the
decision) and to four AVL Drumkits by Robin Gareus (plugin GPL-2+,
samples CC-BY-SA-3.0 according to `/usr/share/doc/avldrums.lv2/copyright`; the
catalog contains only kit and preset names, no samples).

## Models (do not ship)

| Model | License | Source of the statement | Ship? |
| --- | --- | --- | --- |
| basic-pitch (`nmp.onnx`) | Apache-2.0 (license of the repo; no file of its own in the model folder) | `github.com/spotify/basic-pitch`, README | no, download |
| HT-Demucs v4 (export adowu) | MIT | model card `huggingface.co/adowu/htdemucs-onnx` | no, download |
| HT-Demucs 6s (export StemSplit) | MIT | model card `huggingface.co/StemSplitio/htdemucs-6s-onnx` | no, download |
| CLAP `larger_clap_general` (export Xenova) | Apache-2.0 according to the base model; the export itself names none | `huggingface.co/laion/larger_clap_general`, `huggingface.co/Xenova/larger_clap_general` | no, download |
| MVSep Mega 53 | weights MIT according to the author; he does not hold all rights to the training data | `github.com/ZFTurbo/Music-Source-Separation-Training`, issue #245 (2026-09-25) | no, only with `MEGA53=1` |

The earlier note in `tools/fetch_ml.sh` that some HT-Demucs exports
were CC BY-NC does not apply to the downloaded exports: both
model cards say MIT (comment there adjusted). The upstream repo `facebookresearch/demucs` names
MIT for the code and no license of its own for the weights.

## Duties from AGPLv3 for publishing

- `LICENSE` and `THIRD_PARTY_LICENSES.md` into the repo and the AppImage.
- Offer the source code for the AppImage: link to the GitHub repo and the tag
  of the release.
- Put the license texts of the building blocks into the AppImage (ONNX Runtime notices,
  Web Awesome license, Rubberband `COPYING`, JUCE and engine licenses):
  `tools/build_appimage.sh` does this (`usr/share/doc/unidaw/`, list in
  `docs/appimage.md`). The place of the source code is given by `UNIDAW_SOURCE_URL`
  at build time (file `SOURCE`, command `licenses`).
- AGPLv3 § 13: unidaw serves the Flow UI over the network (HTTP). Whoever
  changes unidaw and offers it to others over the network must offer the
  source code. A link "Source code" with a license note in the UI covers
  this — a task of its own.
- The own engine fixes are patches in `dawd/patches/`;
  they are part of the published source code.

## No longer needed compared to the closed-source plan

The earlier closed-source plan provided for commercial licenses for JUCE and
Tracktion and the replacement of Rubberband. Under AGPLv3 this is no longer needed:
JUCE and Tracktion run under their free license (without the
Tracktion branding duty, which belongs to the commercial Personal tier),
Rubberband may stay.
