# Engine benchmark

Measures the Tracktion Engine with dawd's routing code (`Routing.cpp`, `Feedback.cpp`):
16 user tracks with one 30 s audio clip each, 0/1/2/4/8 modules (built-in effects)
as a chain per track to Main. Modes: `tebench <dir> [render|blocks|helm|live]`.

## render (default)

- `buildMedianMs` — graph rebuild (`createNodeForEdit` + `prepareToPlay`), median of 7
- `edgeOpUs` — one edge in the model (`disconnectNodes` + `connectNodes`, per op)
- `render1ThreadMs` / `renderAllMs` — offline render 30 s, block 512, 44.1 kHz
- `rtf1` / `rtfAll` — real-time factor (30 s / render time)

## blocks / helm — dropout indicator

Every 512 block timed on its own (renderer path without a file): mean, p99,
maximum and blocks over the real-time budget (11.6 ms at 44.1 kHz), with 1 thread
and all cores. `helm`: N MIDI tracks with one Helm instance each (LV2, from
`~/.lv2`) and four-note chords; `peak` checks that it sounds.

## live

Plays through the real device (ALSA → PipeWire, master at −100 dB, so silent)
for 15 s each: XRuns of the device (ALSA underruns) and CPU load of the engine
(`DeviceManager::getCpuUsage`, mean/max). Caution: Tracktion mutes the
output when the CPU load exceeds 98 % (`setCpuLimitBeforeMuting`).

```
cmake -S bench/engine -B bench/engine/build -DCMAKE_BUILD_TYPE=Release
cmake --build bench/engine/build -j$(nproc)
bench/engine/build/tebench_artefacts/Release/tebench /tmp/tebench > result.csv
bench/engine/build/tebench_artefacts/Release/tebench /tmp/tebench blocks > blocks.csv
bench/engine/build/tebench_artefacts/Release/tebench /tmp/tebench helm > helm.csv
bench/engine/build/tebench_artefacts/Release/tebench /tmp/tebench live > live.csv
```

Results from 2026-10-14 (AMD Ryzen 7 4800H, 16 threads) are next to it as CSV.

Not measured: third-party VST3 plugins (none installed), effect plugins from
third-party vendors, load from other programs on the desktop.
