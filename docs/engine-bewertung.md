# unidaw — assessment of the Tracktion Engine

How well does the Tracktion Engine carry unidaw, what does it lack, and is
a switch worth it? As of 2026-10-14. The measurements come from
`bench/engine/` (raw data as CSV there), the implementation afterwards from
the commits `17c2325` to `125795b`.

**Decision: keep and extend the Tracktion Engine, do not replace it.**
The engine is not the bottleneck. Audio performance and features are
enough, it can already do most gaps of the feature longlist — only the
unidaw command was missing. A switch costs months and brings no
alternative that fits better.

## Starting point

| Aspect | State |
| --- | --- |
| Engine | Tracktion Engine 3.5.0 on JUCE 8.0, Git submodule |
| unidaw code | about 7,300 lines of C++ (before 14.10.) |
| Engine calls | about 460, most in `Routing.cpp`, `Media.cpp`, `Processing.cpp` |
| Storage format | every tree node is its own `.tracktionedit` file |
| Audio driver | ALSA (via PipeWire); JACK via pipewire-jack with `UNIDAW_AUDIO=jack` (built in when the JACK headers are there), see `docs/live-audio.md` |
| Plugin formats | VST3, LV2, built-ins; no CLAP (JUCE 8.0 cannot do it) |
| Tests | suite against the command API, independent of the engine |

## Performance

Measured on an AMD Ryzen 7 4800H (8 cores, 16 threads), block 512 at
44.1 kHz, 16 tracks with an audio clip, modules as a chain per track.

| Modules | Graph rebuild | Render 1 thread | Render 16 threads | worst block (16 threads) |
| --- | --- | --- | --- | --- |
| 0 | 0.3 ms | 28× real time | 39× real time | 0.2 ms |
| 16 | 1.2 ms | 15× | 25× | 0.4 ms |
| 32 | 2.6 ms | 9× | 18× | 3.1 ms |
| 64 | 7.0 ms | 4.3× | 9.2× | 0.8 ms |
| 128 | 19.5 ms | 2.0× | 3.8× | 2.4 ms |

- **Real time:** not a single block over the budget of 11.6 ms, not even
  with 128 modules or 32 Helm instances (LV2, real third-party plugin).
  Live over the device (15 s per scenario): 0 XRuns, CPU load at most
  17 %.
- **Multi-core:** per block the engine scales well (128 modules: 3.5 ms →
  0.8 ms with 16 threads). The file render scales less (factor 1.5–2.1),
  because writing and waiting are added there.
- **Graph rebuild:** every structural change (`connect`, `addPlugin`)
  rebuilds the whole graph, on the main thread, not on the audio thread.
  The cost grows faster than linear (twice as many modules ≈ 2.8 times),
  but stays at about 20 ms for 128 modules. No reason for a switch.
- **Edge case:** with only one thread, one block took 11.3 ms with 32 Helm
  instances. unidaw plays live with all cores.
- **Latency** is a setting in unidaw (ALSA 512 × 4 buffers ≈ 45 ms), not
  an engine limit. For live: JACK at 64 frames, see `docs/live-audio.md`.
- Not measured: VST3 plugins from third parties (none installed), load
  from other programs.

## Engine quirks that unidaw works around

Each of them cost time while building — read before changing these areas.

| Quirk | Consequence | How unidaw handles it |
| --- | --- | --- |
| `TempoSetting::setBpm` converts all positions in the edit to their beat position | Sections and clips move on a tempo change (30 s → 40 s) | `set (…, remap = false)` in `applySectionTempos` |
| Tempo ramp (`tempo::Sequence`): at a time signature change in the middle of a ramp, the segment starts with the tempo at the start of the ramp; the number of steps (4 per beat) jumps with the length | The end point of a ramp does not hit the second of the section start by itself | `applySectionTempos` adjusts the beat of the end point (`settle`, also after the time signature change); test tempo_ramp_flow (time signature change behind the ramp, 2026-10-25) |
| `MidiClip::mergeInMidiSequence` reads timestamps as absolute edit time | Notes in sections from t > 0 landed before the clip | `mergeNotesRelative` shifts by the clip start |
| The renderer always includes child tracks of an allowed track | All tracks run into the void track — `tracksToDo` does not filter | Stems and `analyze {track}` filter via `allowedClips` |
| `endAllowance` has no effect in the file render | The tail was missing | `tail` extends the range itself |
| The graph is acyclic, sends with feedback are silently dropped | No feedback via AuxSend | own plugin pair with a ring buffer (`Feedback.cpp`) |
| A directly set CachedValue does not reach its AutomatableParameter | Value does not change audibly | Feedback level/delay via `setParameter` |
| `LevelMeasurer` holds raw pointers to clients | Risk of a crash when a track or edit goes away with a client registered | `executeOp` unregisters all clients before every mutation (`clearMeters`) |
| New edits have a master volume of −3 dB (`Edit::Options::defaultMasterVolumedB`); the renderer does not include it (`Renderer::Parameters::useMasterPlugins = false`) | Playback on the device is 3 dB quieter than render and `analyze` (measured 2026-10-26: main −26 dBFS, device output −29 dBFS) | `unityMasterVolume` in `ensureRouting` sets the default −3 dB to 0 dB (new and loaded edits, another value stays; [decision](decisions/2026-10-26-master-0db.md), test master_unity_flow) |
| Output muted from 98 % CPU load (`cpuLimitBeforeMuting`) | Sudden silence on overload | known, no change |
| `renderToFile` with a thread needs the progress UI | does not run headless | direct task pattern (`createRenderTask` + `runJob`) |
| Stored ALSA layout with 64 ghost channels | loads on every start | `DawdEngineBehaviour` describes the wave devices itself |
| Render precheck on pure synth graphs | "Didn't find any audio to render" | `render {force: true}` |
| Offline render reads with a 5 s timeout per block (`WaveNodeRealTime`: `isOfflineRender ? 5s : 0ms`; `AudioFileCache::CachedFile::read` waits with `yield`, then silence). The `AudioFileManager` keeps the length of a file in the cache | If a file is missing that the engine knows but never opened (e.g. warp, FX or freeze file deleted right after writing, base snapshot after `treeCompact`), every block waits 5 s — `render`/`analyze` practically never return, the message thread stands still (also `ping`). A file that is already mapped keeps reading (Linux); for one already missing at load, `render` returned `ok` without a hint | `runRender` checks the files of the render range beforehand (`missingMedia`) and reports clip and file; `state.missingFiles`, clip `missing` (2026-10-26, test missing_media_flow). Live playback does not wait (0 ms). A block that still comes too late (machine under heavy load) is silence without an error, only `AudioFileCache::hasCacheMissed` says so: a frozen stem lost one block of 512 samples (2026-12-13, −28.4 dB against the live stem). `runRender` then renders again, at most three tries, then it fails with an error (test render_cache_miss_flow) |
| JUCE LV2 host: `prepareToPlay` saves the state from the ports and then overwrites the parameter cache | Values set before the first render/play (or between two `prepareToPlay`) were silently lost — the display was right, the sound was not (LSP EQ, x42) | Patch `dawd/patches/juce-lv2-pending-parameters.patch` (via `patches/apply.sh` at CMake configure and `tests/run.sh`), upstream PR to JUCE open; test `lv2_params_before_render_flow` |
| JUCE LV2 host: `getStateInformation` reads the control ports, set values only get there in the next `processBlock` | Without a running audio graph (no device, `--no-audio`, never played, after `releaseIdleGraph`) a fresh `setParameter` value was missing in the undo snapshot, edit file and branch — `setParameter`, `undo`, `redo` gave the old value (x42-eq) | Patch `dawd/patches/juce-lv2-state-pending-parameters.patch`: pending port values into the ports before saving; test `lv2_state_without_graph_flow` (2026-10-24) |
| The same for values that only reach the plugin in the audio block: LV2 patch parameters (JUCE-built LV2 like testgain) and the component of a VST3 that does not take over parameters from the controller itself (Dragonfly; JUCE VST3 like testgain take them over) | Without an audio block since setting, the value is missing in the saved state; for LV2 patch parameters, `listParameters` shows the default value after loading until the plugin computes once | Patch `dawd/patches/tracktion-flush-pending-values.patch`: without a graph, only the affected plugin gets 1 sample of silence when saving and after restoring (0 samples were not enough for Dragonfly), prepared once before; test `lv2_state_without_graph_flow` (2026-10-25) |
| JUCE LV2 host: an open editor puts changes into the instance's queue, only `processBlock` empties it; `prepareToPlay` rebuilds the instance | For an instance never prepared, editor changes were lost | Patch `dawd/patches/juce-lv2-ui-messages-prepare.patch`: waiting messages move into the new instance; an open editor window counts as "values pending" when saving (Tracktion patch above). Only backed by the code — without a display no test with a real window |
| JUCE LV2 host: the programs are the plugin's presets in the order of `lilv_plugin_get_related`, a set ordered by node address (`lilv_ptr_cmp`) | The order changed between builds: program N loaded another preset than the catalog measured under that number (MDA JX10: 48 of 52 presets and every explored sound, MDA Piano, MDA ePiano) | Patch `dawd/patches/juce-lv2-preset-order.patch`: JUCE sorts the preset URIs, the numbers stay as long as the installed presets do. Preset catalogs renumbered by preset name. The explored JX10 sounds had loaded program N of the order at that time, their base name was wrong: base = the preset under N in the preset catalog of that time, checked by rendering every sound (findPresets like); 29 got another base that reproduces them, 53 no base reproduced were removed (1072 left). Test `lv2_program_order_flow` (2026-12-17) |
| JUCE LV2 host: the format unpacks the LV2 spec bundles (~100 files) into a `TemporaryFile` folder (`<tmp>/temp_<hex>`) that only its destructor deletes | Every unidaw, plugin host or scan child that died (SIGKILL in tests, crash) left one behind; on 2026-12-13 9114 of them used up the inodes of `/tmp` (tmpfs) and the suite failed with "No space left on device" | Patch `dawd/patches/juce-lv2-resource-folder-cleanup.patch`: folder `<tmp>/juce_lv2_<hex>` with a lock file (`flock`) held while the process lives; a new LV2 format first deletes the folders older than 60 s whose lock is free (also across PID namespaces, no PID reuse). Test `lv2_temp_folder_flow` (2026-12-21) |
| VST3 with dynamic parameters (Surge XT, Surge XT Effects) | Names/texts of "FX Parameter n", "FX A1 Param 3", "M5: -" only after the plugin has processed audio; unidaw only builds the graph when playing — after `treeOpen`, checkout, undo, auto node, `loadPreset` and as a new instance, the raw names stayed until the first render (field test 1n P3, 1m P4). Surge XT reports the real names from the 12th `processBlock` (16 × 1 sample were enough, 11 × 256 were not), asynchronously via the message thread | `settleParameterNames` (`EngineHelpers.cpp`, after every changing op in `executeOp`): new instances and the module after `loadPreset`/`setPluginFile` without a graph get 32 × 1 sample of silence via `passPendingValuesToPlugin` (Surge ≤ 3 ms, Diva in the sandbox ≤ 6 ms); then `syncPluginParameters` reads names and values in the same op (Surge's report comes from its own message thread, `restartComponent` only ran after the op — under load even after the next one: `surge_names_flow` was flaky, 2026-10-29); at the start of the next op `rememberSettledNames` compares once more (if a graph ran) and remembers the names so that an auto node in the same op gets them. Open: after an FX type change via `setParameter` (Surge XT Effects), silent blocks do not help (not even 16 × 256, `prepareToPlay`, `isPlaying`), only a render does — short note: then render once. Test `surge_names_flow` (2026-10-26) |
| VST3 state that the plugin only takes over in the block (Surge XT: `setStateInformation` only queues the patch, the next block loads it) | On `setStateInformation` JUCE syncs the controller immediately (`setComponentState` → `kParamValuesChanged`) — before loading. After that, Surge never reports the new values (no output parameters, no `kParamValuesChanged`; log 2026-10-29). After `loadPreset`, `listParameters` showed the values of the previous preset, a `setParameter` to the old value never arrived (retrigger stayed off, render 1 random) | Patch `juce-vst3-sync-controller`: `VST3Client::syncControllerWithComponent()` gives the controller the current state of the component and reads titles and values again; `syncPluginParameters` (`EngineHelpers.cpp`) calls it after the silent blocks (`settlePluginNow` in `loadPresetEntry`, `settleParameterNames`), in the sandbox via the host op `info {syncController}`, then `refreshParameterValues` (patch `tracktion-refresh-parameter-values`). Test `surge_values_flow` (2026-10-29) |
| Surge macros ("M1" … "M8"): `getText` always shows the current value, not the one passed in | `listParameters` reported min = max, `setParameter {text|real}` computed via the flat text and silently set 0 (field test 1m P12) | `textIgnoresValue` (`PluginSettings.cpp`): min/max empty, `real`/`text` with the error "set it with value 0..1"; `value` works. Test `surge_names_flow` (2026-10-26) |
| 4OSC with unison (more than one voice per oscillator): `MultiVoiceOscillator::process` then only computes with spread, pan has no effect | Pan 1 hard left / pan 2 hard right changed neither level L/R nor correlation (field test 1m P7, synth with 4 voices, spread ±80–100 %) | Patch `dawd/patches/tracktion-fourosc-unison-pan.patch`: pan as balance on top of the spread setting as with one voice, sample-identical in the middle; test `fourosc_pan_flow` (2026-10-26) |
| `juce::MidiMessageSequence::updateMatchedPairs` pairs note-on and note-off in order | Same pitch overlapping (note extended by 0.05 s): the later note got the note-off of the earlier one (0.05 instead of 1.0 s), in every instrument and voice mode (field test 1f P11, "4OSC Mono") | `parseNotes` (`EngineHelpers.cpp`) untangles beforehand: the earlier one ends when the later one starts (like `createDefaultPlaybackMidiSequence` when playing), note-offs before note-ons; test `note_overlap_flow` (2026-10-26) |
| External plugin instances are not deleted when the edit is torn down, but queued (`AsyncPluginDeleter`, one per 100 ms tick) | Node switches block the ticks; with fast switching, instances piled up (nachbau-12 with 2× Surge XT: 38 MB per switch, 4.2 GB after 140 switches; undo loads the same way) | `DawdEngineBehaviour::doAdditionalInitialisation` sets `setDeletesPluginInstanceSynchronously (true)` — unidaw has no plugin windows; afterwards 344 MB after 140 switches, checkout 0.30 → 0.27 s, undo 0.75 → 0.29 s (2026-10-20) |
| A disabled internal plugin in a rack stays in the render graph and keeps reporting its latency, but does not delay (only external plugins get a substitute delay); the render throws away the reported latency at the start | Track renders without the master chain (`analyze {track}`, `compare* {track}`, `renderStems`) were early by the latency: limiter 78 samples (1.8 ms, flipped open/closed verdicts of the hats), pitch shifter 8192 samples (186 ms) | The module's rack is bypassed, not the plugin (`bypassTarget` in `ops/Processing.cpp`, as with freezing); test `grid_bypass_flow` (2026-10-24) |
| A file render starts at `start`: running notes start again there, instruments and effects keep the state from the end of the previous render (despite the engine's `flushAllPlugins`) | `analyze {track, start, end}` measured a short window differently depending on what came before: Surge XT "Cyber Pad", 2.00–2.06 s first measurement −44 dB, second −32 dB, full render −30.6 dB (2026-10-30); 4OSC with attack 1.5 s −16.4 instead of −6.9 dB | Fixed pre-roll in `renderMixRange` (`ops/Processing.cpp`): render along from up to 2 s before `start` (from 0 s), the file only contains the window, limiters measure from `start` ([decision](decisions/2026-10-30-analyse-vorlauf.md)); test `analyse_vorlauf_flow` (2026-10-30). Since 2026-12-11 every offline render first brings the plugins to silence (`silencePlugins` in `EngineHelpers.cpp`: `reset()` — the engine resets only on a new sample rate or block size —, external plugins all notes off and silent blocks until quiet, because their `reset()` keeps voices, e.g. Surge XT), and a MIDI note sounding at `start` extends the pre-roll to its start (at most 30 s) ([decision](decisions/2026-12-11-analysis-render-from-silence.md)); test `analyse_vorlauf_reset_flow` |
| The engine's warp time in real time (`WarpMap` in the beat path of `WaveNodeRealTime`): its own stretcher before the tempo stretcher, the speed changes per block; only effective with autoTempo/autoPitch; wrong source time before the first marker; the path via a proxy file (`WarpTimeRenderJob`) needs proxies, which unidaw turns off | Clicks on markers were ±20 ms (120 BPM) or ~90 ms too late (60 BPM) off the beat (measured 2026-10-26) | Patch `dawd/patches/tracktion-warp-realtime.patch` (2026-10-31): one stretcher; the `TimeRangeReader` maps the warp time of each block to the source time, the `TimeStretchReader` sets the ratio per fed-in piece from the map at the position Rubberband is currently computing (384 samples behind the feed; per output block it was off by up to 7 ms). Onsets ±3.5 ms (44.1 kHz) or ±4.5 ms (48 kHz) in the render, `warpClip` 0.01 s instead of 1.7 s (200 s source) or 5.6 s (live instance), no file. unidaw keeps the markers as `DAWDWARP` on the clip and passes them to the engine via `EngineBehaviour::getWarpPointsForClip` (not the WarpTimeManager); the clip plays the original file with followTempo. Until 2026-10-30 `warpClip` rendered offline (Rubberband with keyframe map, ±5 ms, one file per change). Tests `warp_clip_flow`, `warp_realtime_flow` |
| Loop in the time path (no followTempo) with speed ≠ 1: the node reads the loop start as a file second, the model (`setSpeedRatio`, limit) as a timeline second | Loop in the wrong place as soon as a stretched clip loops | `loopClip` only with speed 1 or followTempo; `stretchClip` rejects looping clips |
| Real-time Rubberband wrapper (`RubberBandStretcher::processData`, `tracktion_TimeStretch.cpp`): after every restart (clip start, loop restart, jump) it discarded the pre-roll (`getStartDelay`, 512 samples at 44.1 kHz) only 256 samples per call and already output 256 samples in the same call | Instead of the first 256 samples of audio came pre-roll (almost silence); an onset exactly at the clip or loop start was missing for up to 5.8 ms (the rest of the half block, in the render with clip start in the first half of a 512 block; every loop restart), after that everything was right — measured on clips with followTempo (also looped); according to the code, every clip with a real-time stretcher runs through the same wrapper (warped — since 2026-10-31 with changing ratio, patch tracktion-warp-realtime —, `stretchClip ratio`, audio `transpose`). Rubberband alone (pad + StartDelay) does not attenuate: reproduced with the wrapper's call pattern (2026-10-26) | Patch `dawd/patches/tracktion-rubberband-start-delay.patch`: first the whole pre-roll away, then output; test `stretch_edge_flow` (clip start percussive/melodic, trimmed, loop restarts) |
| The clip offset is in seconds, also for clips with followTempo (`getOffsetInBeats` = offset × beats/s at the clip start) | If the section tempo changes, the material of a clip with an offset shifts by offset·(1 − old/new) beats (warped clips almost always have an offset) | Section ops and `treeCompact` remember the offset in beats beforehand and restore it after `applySectionTempos` (`followTempoOffsets`/`keepOffsetBeats`); test `tempo_offset_flow` (bpm, ramp, time signature change, inherited tempo after `moveSection`), `warp_clip_flow` (60 BPM on the beats). Under a ramp, onsets in the render are up to ~8 ms behind the beat of the tempo track (measured 2026-10-26) |
| A clip from a compressed file (ogg, mp3; flac unchecked) stops the render | `analyze`/`render` never return, the daemon hangs | `insertAudioClip` decodes compressed files once to `media/<name>.<ext>.wav` (`playableAudioFile`) — clips only point to WAV/AIFF |
| The engine checks the MIDI ports (ALSA) every 4 s; if a port is added or goes away (any program on the machine), it rebuilds the devices of all playback contexts (`clearAllContextDevices` → `clearNodes` with `discardRecordings`) | A running recording was discarded, the transport stopped, `record off` reported "not recording" (`lane_active` was flaky in the suite); likewise the first MIDI scan of an instance during an audio recording | Patch `tracktion-midi-rescan-while-recording`: the new list waits until no transport is recording; test `record_survives_midi_rescan` (2026-10-26) |
| The same rebuild of the devices (`releaseDeviceList` → `clearNodes`) also stops the playhead; the transport timer (`TransportControl::timerCallback`) sees "transport plays, playhead does not" and stops playback | A port change during playback ended playback; under load the second MIDI scan of a fresh instance came shortly after `play`, `listen_flow` saw `playing: false` at position 0 after solo (about 1 in 30 runs) | Patch `tracktion-midi-rescan-while-playing`: the playhead keeps running if it was running and no recording is running; the following restart builds the graph. Test `play_survives_midi_rescan` (position keeps running after the scan); `listen_flow` under load 0 of 80 (2026-11-20) |
| Writer thread of the temp file (`ThreadedEditFileWriter` in `tracktion_EditFileOperations.cpp`): shared resource, ends with the last `EditFileOperations`; the destructor wakes it via `flushAllFiles()` and only then sets the exit flag, `stopThread()` only wakes its own event, not `waiter` | If the thread gets its turn between the two under load, it sleeps `waiter.wait (1000)` again: saving after a mutation holds the message thread for 1.0 s (`warpClip` in `warp_realtime_flow` next to the suite; 2026-11-20 with 600 `trackMix` next to the suite: 0–3 ops with 1005 ms) | Patch `dawd/patches/tracktion-edit-file-writer-stop.patch`: first the exit flag, then wake `waiter`; afterwards 0 of 1800 ops over 30 ms (2026-11-19) |
| `EditFileOperations::save` moves `.tmp_<Edit>` onto the edit file via `File::moveFileTo`; JUCE first deletes the target and then renames | For a moment the node file is missing: under load `listen_flow` once in 60 runs saw "No such file" right after `renderNode` (autosave was running); a crash in the gap leaves only `.tmp_node-N` behind | Patch `dawd/patches/tracktion-save-replace-file.patch`: `File::replaceFileIn` (one `rename()` over the old file, like `XmlElement::writeTo`); test `node_save_atomic_flow` checks via inotify that the node file is never deleted (2026-11-20) |
| Bent automation ramps (point curve ≠ 0): `AutomationCurve::getValueAt` and the curve editor put the Bezier control point at curve × 2 (limited to −1..1), the `AutomationIterator` of playback and render at curve | The same curve sounded flatter than its value at the playhead and its drawing (bend 0.4: level at the middle of a ramp 0.07 instead of 0.013) | Patch `dawd/patches/tracktion-automation-bezier-render.patch`: the iterator uses curve × 2 as well; `readAutomation` returns the segment as `shape` from `getValueAt`, the lane draws it; test `automation_bezier_flow` (2026-12-04) |
| The modifier list of a parameter (`AutomationSourceList`) is created on first use and adds a listener to the ValueTree of the edit; for a parameter with only a curve that first use was `updateFromAutomationSources` on an audio thread | Two threads changed the same listener list; the edit read freed memory when the project was closed: SIGSEGV in `ValueTree::SharedObject::sendParentChangeMessage` (once on 2026-12-22 under load, `setAutomation` with a live graph, then `treeClose`) | Patch `dawd/patches/tracktion-automation-source-list-thread.patch`: the audio threads only use a list the message thread has finished; a list created off the message thread is logged. Test `automation_source_thread_flow` (2026-12-23) |
| `AutomationSourceList::cachedSources` is a plain `ReferenceCountedObjectPtr`: the message thread swaps it when a modifier is added or removed, the audio threads copy it without a lock | An audio thread could read the pointer, the message thread free the list, and the audio thread then count and visit freed memory; it could also be the last holder and delete the sources (ValueTree listeners) itself. ThreadSanitizer reports the race within 45 s of `setModifier`/`clearModifier` while playing; no crash of a normal build is known | Patch `dawd/patches/tracktion-automation-source-list-swap.patch`: a spin lock only around copying and swapping the pointer; replaced lists stay with the message thread until no audio thread holds them. Test `modifier_swap_flow` (2026-12-23) |
| JUCE `XEmbedComponent` (Linux): a `ConfigureNotify` of the embedded plugin window posts `callAsync ([this] …)` without checking that the component still exists | A plugin window closed right after a size change: the late call read freed memory, SIGSEGV of unidaw or the plugin host (rarely, under load; kernel log of 2026-12-23) | Patch `dawd/patches/juce-xembed-resize-after-close.patch`: the call holds a `Component::SafePointer` and does nothing once the window is gone; test `plugin_window_close_resize_flow` (2026-12-23) |

Three findings were in unidaw itself: the HTTP server only read
`Content-Length` in this spelling (Node `fetch` sends lowercase), and
narrow literals with non-ASCII characters arrived as Latin-1 — labels
with "·", "→" go through `juce::String::fromUTF8`. Without `Cache-Control`
Firefox stored every POST answer as its own cache entry (UI polls ~14/s;
2026-10-20: 400,000 entries, 2.2 GB, cache thread constantly busy, the page
hung) — every answer now carries `Cache-Control: no-store`.

## What the engine lacks

| Missing | Model | Relevance for unidaw |
| --- | --- | --- |
| Plugins in their own processes | Bitwig, REAPER | Medium: a crash ends the daemon — autosave and restart limit the damage |
| CLAP plugins | Bitwig, REAPER | Medium |
| Incremental graph rebuild | REAPER | Low: about 20 ms at 128 modules |
| Graph with loops, free matrix | REAPER, Bitwig | Low: rebuilt in unidaw |
| Tempo detection, spectral analysis | Logic, Live | Medium: for analysis commands |
| Video in the timeline | Cubase, Logic, Pro Tools | only for film music |
| Surround and Atmos | Pro Tools, Logic | only when needed |
| High-quality built-in effects | all major DAWs | Low: quality comes via VST3/LV2 |

Already in the engine, but switched off in unidaw by a compiler switch:
timestretch (Rubberband, SoundTouch), ARA (Melodyne), JACK. MP3 export
needs the LAME encoder.

## Options

| Option | Effort | Risk |
| --- | --- | --- |
| **Extend** (commands for existing engine functions) | S–M each | low |
| Plugins in their own processes | L–XL | medium (latency, audio handover) |
| Replace with libardour | months | high: not meant as a library, migrate all projects |
| Build our own | years | very high |
| Remote-control REAPER/Live/Bitwig | weeks | high: closed, no song tree, no headless |

Replacing would mean rewriting about 460 engine calls and migrating all
`.tracktionedit` projects; the API suite would be the safety net. Best
send engine bugs as a pull request to Tracktion instead of maintaining an
own fork.

## License

Tracktion Engine: GPLv3 or commercial. JUCE 8: **AGPLv3** or commercial —
the AGPL also applies to use over the network, and unidaw is an HTTP
daemon. Plan (as of 2026-10-14): first own use, sales later. As open
source under GPL/AGPL this works without license costs; closed source or
as a service needs commercial licenses from both vendors. The choice of
engine does not change that — every embeddable alternative is under GPL.

## Implemented on 2026-10-14

| Step | Commit |
| --- | --- |
| Crash protection: autosave, clean shutdown, `--session`, `Restart=on-failure` | `17c2325` |
| Automation over song time, volume/pan in `trackMix` | `fb5d58e` |
| Measurement gaps: block times, Helm, live run (results above, `bench/engine/`) | `41e433a` |
| Tempo and time signature per section | `a8fb8cf` |
| Render options and stems | `c5738b5` |
| Metering and loudness analysis (`levels`, `analyze`) | `125795b` |

Details on each feature: `ARCHITECTURE.md` (crash protection, tempo,
automation, routing).

## Open

- Real plugin isolation — postponed until third-party plugins run
  regularly or sales come up.
- ~~Batch command for agents~~ — done 2026-10-14 (`batch`; the graph is
  only rebuilt after the whole batch).
- From the longlist: freeze/flatten, comparison with a reference track,
  ~~Bezier automation~~ (done 2026-12-04, `setAutomation` bend), ~~tempo ramps~~ (done 2026-10-25, `updateSection`
  ramp), live LUFS display.
