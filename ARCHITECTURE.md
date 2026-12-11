# unidaw — Architecture

This document is binding for changes to the repo: layers, flow and ways to
extend, in detail.

unidaw is the standalone DAW of unihad: a headless daemon on the Tracktion
Engine. People (flow UI in the browser) and agents (MCP) speak the same
command API; every mutation is an event. The song is a tree of variants
(each node is its own edit state with actions).

## Layers

```
Browser (/ui) ─┐
MCP agent ─────┼─> POST /command ─> executeOp ─> Guards ─> Handler ─> Edit
Scripts/tests ─┘                      │              │
                                      │              └─> events.jsonl
                                      └─ Version (stateVersion)
```

1. **HTTP entry** — `source/main.cpp`, `source/HttpServer.h`.
   Routes: `POST /command`, `GET /ui`, `GET /health`, `GET /audio?path=`,
   `POST /upload?name=`, `GET /progress`. The server thread accepts and
   reads the requests one after the other. It puts commands, in the order
   they arrive, into the queue of the MessageManager thread with
   `callAsync` (the Tracktion layer is not thread-safe). The reply waits on
   its own thread per connection. This is how `/progress`, `/health`,
   `/audio` and `/ui` keep answering while a long command holds the
   message thread. `GET /progress` (`source/LoadStatus.h`, not an op, not
   logged) is the load status for the loading bar of the UI: the running op
   with its phase (saving, node edit, plugins i/n with plugin name,
   routing, samples, audio graph), duration, `last` (the op that finished
   last, with duration and loaded plugins) and `background` (jobs, sound
   analysis). `/health`, `/progress` and the op `state` also carry
   `binaryReplaced`: unidaw notes its binary at start (`/proc/self/exe`:
   device, inode, mtime; `source/Resources.*`) and reports `true` once that
   file is another one or gone. The UI, test projects and guides are read
   at runtime, the binary only at start — after a rebuild without a restart
   the page offers ops the old binary does not know. The Flow UI then shows
   the bar "unidaw was rebuilt — restart it to use the new build", and a
   failing test project names this reason.
   `executeOp` reports every op except the display polls,
   `loadNodeEdit` reports the phases, the engine reports every external
   plugin (`DawdEngineBehaviour`). SIGPIPE is off: a client that aborts
   during its command no longer ends unidaw. Before every route the server
   checks host, origin and, for POST, the token (section "Securing the
   localhost API").
2. **Dispatcher** — `source/OpRegistry.{h,cpp}`. One table with all ops:
   name, family, `mutating` (counts the version, is logged), guards (needs
   edit/tree, not during recording), handler. `executeOp` checks guards,
   counts the version, calls the handler, logs the event. `listOps`
   returns the table to agents. An unknown op fails with `unknown op:
   <op> - read the song (tracks, sections, modules) with state, all op
   names with listOps` (agents guessed `listTracks`, `help`).
3. **Ops per family** — `source/ops/`:
   - `Session.cpp` — project open/close, directories, daemon lifecycle,
     `batch` (several commands in one call: each one goes through
     `executeOp`, so guards, auto-branch, version and log apply per
     command; `stopOnError` is the default; not transactional;
     `quit`/`batch` are forbidden inside; the batch itself is not logged)
   - `TestProjects.cpp` — test projects of the features
     (`listTestProjects`, `openTestProject`; section "Test projects")
   - `Guides.cpp` — guided steps (`listGuides`, `guideStart`,
     `guideNext`, `guideStop`, `guideState`; section "Guided steps")
   - `Agent.cpp` — agent chat (`agentStatus`, `agentStart`, `agentSend`,
     `agentStop`; process and stream in `source/AgentCli.*`; section
     "Agent chat")
   - `Tree.cpp` — song tree (seed, branch, checkout, reset, status,
     `bounceNode`: the mix of a node as a child node, like a seed — one
     track "Bounce" with `bounces/node-<id>.wav` (the clip is named after
     the file, `setClip {rename}` gives it a free name — audio and MIDI,
     unique in the lane group; clip popover "Name"), the sections with tempo
     and time signature, and the markers (partial bounce: those of the
     section; if it ramps, the following section is included as target),
     collect action `bounceNode` with file; it creates the node itself,
     so it is not in `actionKindOf`; undo removes it),
     settings (`treeSettings`), undo/redo
   - `Compact.cpp` — compact the project (family tree):
     `treeCompactPreview` (dry run, read-only, returns a plan token),
     `treeCompact {plan}` (runs only with the token of the current plan)
   - `Sections.cpp` — song structure (create, adjust, move, copy, delete —
     `deleteSection` since 2026-10-15, can be brought back with undo); all
     ops work on the time range (section "Sections as time ranges")
   - `Media.cpp` — audio/MIDI: record (multi-track), insert, monitor, take,
     inputs (listInputs, assignInput, clearInput), clip edit
     (deleteClip, trimClip, moveClip)
   - `Select.cpp` — favorites on material (favoriteClip, favoriteSection)
   - `Processing.cpp` — plugin modules, routing matrix (addPlugin,
     removePlugin, connect, disconnect, routing), parameters,
     render (options: format, sample rate, bit depth, range, tail,
     normalize; `renderStems` filters through allowedClips, because the
     renderer always takes along child tracks of the void track; clip
     render `render {track, name}` also uses allowedClips = the one clip,
     without master chain like the stems, a muted lane sounds for the
     render; `renderBatch`: nodes x ranges x formats in one call, other
     nodes are loaded only for rendering through `loadEditForRender`, mix
     through `renderEditMix`, stems through `renderStemsOf`; synchronous on
     the message thread — a background job would only work with rendering
     outside the message thread; `matchSound`/`tuneSound` render in steps
     instead, section "Rebuilding a sound")/analysis
     (`analyze`, `compareReference`: render a range as float WAV and
     measure it with `measureReader`; for this, `renderMixRange` renders
     up to 2 s of pre-roll before `start` and writes only the window, for
     all callers — decision
     [2026-10-30-analyse-vorlauf](docs/decisions/2026-10-30-analyse-vorlauf.md);
     it measures with `measureReader` — EBU R128, RMS, spectral balance in
     octave bands and in third-octave bands (`thirdBands`, from a second
     FFT over 16384 samples, because a third at 50 Hz is narrower than
     two bins of the 4096 FFT), stereo width (correlation and side/mid as
     mid/side power, overall and per band; `addStereoHints` adds a hint
     when the correlation is below 0); mono references as dual mono; `compareReference` also
     measures articulation and register of both sides through
     `voice::describeVoice` (`articulationOf`, default up to 60 s of
     comparison); before every render `waitForClipRenders` waits until
     reverse-rendered clip copies are finished); upcoming AI processing
     steps will land here
     Plugin window: `pluginWindow` {plugin, open?, x?, y?} shows the editor
     of a third-party plugin in a native window
     (`source/PluginWindows.{h,cpp}`, section "Plugin windows")
   - `Freeze.cpp` — freeze/flatten (family processing): `freezeTrack`
     {track, on?}, `flattenTrack` {track} (section "Freeze/flatten")
   - `ClipFx.cpp` — clip FX (family processing): `processClip` {track,
     name, plugins, tail? | clear} runs an audio clip offline through
     modules (section "Clip FX")
     and `addClipPlugin`/`removeClipPlugin` put audio effects live on a
     clip (`source/ClipChain.{h,cpp}`, section "Live chain per clip")
   - `Analysis.cpp` — music analysis for agents (family processing,
     read-only): `detectTempo` (tempo, beats, time signature, downbeat),
     `detectKey` (key, scale, chords per beat with bar/beat),
     `analyzeStructure` (sections with letter, role, bars, energy, chord
     progression and ready-made `addSection` commands for `batch`),
     `analyzeHarmony` (chroma over time, key, chords and sections for the
     Harmony view, section "Harmony view"); the
     source is a file (`start`/`end` in file seconds, without a project) or
     the mix through `renderMixRange` (from `Processing.cpp`, like
     `analyze`). The signal processing (onsets through a third-octave
     filter bank, chroma, beat tracking, Krumhansl profiles on a key chroma
     with overtones at the root (otherwise a plucked note makes the fifth
     sound like the key), chord templates with Viterbi, features per bar
     and Foote novelty for the structure) has no link to the engine and
     lives in `source/MusicAnalysis.{h,cpp}`
   - Notes from audio (`audioToMidi`, `addMidiFromAudio` in `Analysis.cpp`):
     `source/Transcription.{h,cpp}` — basic-pitch (Apache 2.0) through ONNX
     Runtime (MIT): resampling to 22.05 kHz, 2 s windows with overlap, port
     of the basic-pitch post-processing (onsets, note tracking, Melodia
     trick); overtone ghosts and voice filters in the op, velocity from the
     level at the onset; `legato` (merge fragments, tie to the next onset)
     and `bends` (curve from the contour) through functions in
     `VoiceAnalysis.cpp` (`mergedFragments`, `joinLegato`,
     `onsetVelocities`, `pitchBends`). ONNX Runtime and models are not in
     the repo: `tools/fetch_ml.sh` downloads them to `dawd/third_party/`
     and `dawd/models/`, CMake switches `UNIDAW_WITH_ONNX` on only if the
     library is there. `mode: drums` needs no model: the hits of
     `DrumAnalysis` (`drums::noteHits`, same detector as `describeDrums`)
     become GM notes 36/38/42/46, `sensitivity` sets the level floor per
     instrument (-12 dB × sensitivity); `addMidiFromAudio` puts them onto a
     new track with `pickInstrument` "Drum Kit" and names it "Drums" after
     the clip is in, so a failed clip leaves no track
   - `Stems.cpp` — stem separation as a background job: `separateStems`
     loads the source (file or mix render) on the message thread, separates
     on the job thread (`source/Jobs.h`: JobList in the context, one job
     after the other, progress/cancel atomic) with
     `source/Separation.{h,cpp}` (HT-Demucs as ONNX: 7.8 s segments, 25 %
     overlap, linear ramps) and writes only files; `jobStatus {wait}` reads
     the result — changes to the edit are made afterwards by the agent
     (addClipCommands → batch). A cache hit (`<config>/stems/…`) computes
     nothing and does not go into the pool: the job is already `done` in
     the reply (`cached: true`), even if another separation occupies the job
     thread. Since 2026-10-26 `wait` waits on the thread of the connection
     (`main.cpp` polls the state every 100 ms on the message thread), no
     longer sleeping on the message thread — jobs in steps (below, rebuilding
     a sound) would otherwise not continue.
     Also MVSep Mega 53 (BS-RoFormer, 53 instrument classes): there is no
     ready-made ONNX export, `MEGA53=1 tools/fetch_ml.sh` downloads
     checkpoint, config and MSST code and exports with
     `tools/export_mega53.py` (Python with torch; ~2.8 GB). Load without
     graph optimization; from ONNX Runtime 1.31 this takes 7 s (1.20.1: 5.4
     min per run). `compareClasses` separates own mix and reference and
     assigns own tracks through power spectrograms (share of the class in
     the mix energy per cell, weighted by the track) — a dot product of the
     waveforms fails because of free-running oscillators
   - Timestretch (`stretchClip`, audio `transpose` in `setClip`, Media.cpp):
     Rubberband (GPL) as a single-file build of the engine
     (`TRACKTION_BUILD_RUBBERBAND`, sources through `tools/fetch_ml.sh` in
     `dawd/third_party/rubberband`, CMake switches it on only when the
     sources are there). Stretched clips run with real-time stretching
     (`setUsesProxy(false)`): the engine renders the proxy file through
     timers of the message thread, so a synchronous render before it waited
     for them and blocked the daemon. After every restart of the stretcher
     (clip and loop start) the engine lacked the first 256 samples — patch
     `tracktion-rubberband-start-delay.patch` (`docs/engine-bewertung.md`).
     This path shifts formants with the pitch (no formant option); pitch
     correction of notes in audio uses Rubber Band R3 directly with
     formants preserved and an own pitch tracker (decision
     `docs/decisions/2026-12-11-pitch-correction-approach.md`)
   - Warp markers (`warpClip`, Media.cpp, 2026-10-26): markers pin source
     seconds to beats from the clip start. The clip plays the original file
     with followTempo — the tempo of the LoopInfo = mean from the first to
     the last marker, where source and warp are equal —, and the engine
     runs it through the markers in real time, when playing and in the
     render (since 2026-10-31, decision
     `docs/decisions/2026-10-31-warp-echtzeit.md`): unidaw hands the
     markers to the engine through `EngineBehaviour::getWarpPointsForClip`
     (`realtimeWarpPoints`), patch `tracktion-warp-realtime.patch` computes
     them with the one tempo stretcher (ratio per fed piece, ±5 ms).
     `warpClip` answers at once (0.01 s), creates no file and only rebuilds
     the playback graph (`restartPlayback`). Until 2026-10-30 it rendered
     the whole file offline (Rubberband with keyframe map,
     `media/<name>-warp<N>.wav`, 1.7–5.6 s for a 200 s source, one file per
     change); `playWarpSources` (EngineHelpers, at load) switches such clips
     to the original file, `treeCompact` cleans up the old files. The
     engine's Warp Time (`WarpTimeManager`) stays off. On the clip: child
     `DAWDWARP` {source (original file), length, realtime, MARKER {source,
     warp}} (decision `docs/decisions/2026-10-31-warp-echtzeit.md`);
     `unwarpedFile`, `warpToSource`/`sourceToWarp`, `clipSourceTime`
     (EngineHelpers) convert clip time → second of the original file — also
     for `clipPeaks`. No reverse, no `stretchClip`, no `trimClip` before
     the start of the file as long as markers are set
   - Loop in the audio clip (`loopClip`, Media.cpp): loop range of the
     engine (`setLoopRange` in seconds of the file or `setLoopRangeBeats` in
     beats of the material with followTempo), offset = position in the loop,
     `count` = length in passes. Time path only with speed 1 (the engine
     reads the loop start there as a file second, but converts it with the
     tempo in the model). `trimClip` to the left lets the offset keep running
     in the loop. `state` shows `loop` {start, length, offset, …Beat,
     restarts}
   - Parameters (`listParameters`/`setParameter`, Processing.cpp) through
     `source/PluginSettings.{h,cpp}`: unique names per plugin (duplicates
     through the parameter id), real values with text/unit, settings that
     are not parameters (4OSC: waveform, filter type, effects on). `real`
     is the displayed number in the reported unit everywhere — times in ms
     (also where the text switches between ms and s, e.g. all 4OSC
     envelopes), levels in dB, shares in % 0..100; error messages name the
     unit; recipes (`changedParameters`) and `setAutomation` (`real` per
     point) use the same conversion
     (`docs/decisions/2026-10-24-einheiten-real.md`).
     Level of a track: `faderTrackOf` (routing) returns the fader at the end
     of its own chain (after the effects, before the sum; without its own
     chain the track itself or the instrument of a MIDI track; a send after
     the last module is not a branch, it leaves after the fader —
     post-fader send, `docs/decisions/2026-10-24-post-fader-sends.md`) —
     trackMix, state (`fader`), automation and the level in `levels` use
     it. `syncFaders` moves level, pan and automation to the new place after
     every changing op and at load (mark `dawdFaderOf` on the carrier, last
     value on the track)
   - Sum/splices (Processing.cpp, `planSplice`): `at` start/end/master,
     master with `before` in front of a module of the master chain
     (otherwise behind the existing ones; UI: "+ before" on the master
     module in Simple), levels of replaced edges are kept; an audio effect
     with start on a MIDI track begins at the instrument. `end` does not
     follow sends (marked edges, post-sends of the last module); the
     post-sends move to the new chain end, as with `setChain` (2026-10-24,
     R1). Built-in limiter `source/Limiter.{h,cpp}` (own plugin like the
     feedback pair, through `registerLimiterPlugin`): 4x oversampled,
     lookahead minimum per deque, release, moving average — true peak at the
     ceiling. In the render (`isRendering`, not when playing) it counts gain
     reduction and input (`resetStats`/`renderStats`, from `start` of the
     window — the pre-roll does not count); `analyze` and `compareReference`
     report per limiter in the path `limiters` (reduction mean/maximum,
     crest at the input) with hints. Built-in saturator
     `source/Saturator.{h,cpp}` (`registerSaturatorPlugin`, type
     `dawdSaturator`): the plugin only maps its parameters (Heat, Character,
     Hot, Tilt, Highpass, Bump, Lowpass, Lowpass Slope, Blend, Output, Level
     Match) onto the signal path in `source/SaturatorDsp.h` (no engine or
     JUCE code, so an offline harness can run it): character EQ, tilt and
     high pass before the shaper, 4x oversampled gain of a feedback loop
     (detector on the shaper output turns the gain before the shaper down
     above a knee, with its own attack, release and gain time; off per
     character when its amount is 0), a sag that rings (input level
     through a resonant low pass turns the gain before the shaper down
     above a knee, so it dips again a while after a level drop; off per
     character when its amount is 0), input curve per side
     (slope points at levels 0.003 · 2^k, linear between them, so it stays
     monotonic; all zero = no change), soft clip per side with a
     square term before the knee (it levels off, so the clipped part turns
     symmetric again), one after it and a level follower (bias shift and sag),
     a fine correction table per side on that curve (points at distances
     0.01 · 2^(k/8) from the operating point at rest, linear between them;
     it carries notches and jumps of the harmonics over level; the detector
     of the feedback loop sees the curve without it; all zero = off), low pass after
     it (one table row per eighth of the Lowpass knob, interpolated between
     them: biquads relative to the setting plus a pass band gain — low
     settings also lower the pass band; Soft one section with poles and
     zeros, Steep two low passes and one such section), DC block, fixed level match per Heat. The wet path is one sample
     behind the dry one; the plugin reports the rest of the oversampling
     delay as latency. The numbers of each character sit in one table
     (`characters()`), fitted to measurements of the target sound
   - `SoundMatch.cpp` — rebuilding a sound (family processing, section
     "Rebuilding a sound"): `matchSound`, `tuneSound` as jobs in steps on
     the message thread; measurement from `Voice.cpp` (`SoundMatch.h`)
   - `Presets.cpp` — presets (family processing): `listPresets`,
     `loadPreset` (undoable, no node action), `savePreset`. Sources in
     `source/Presets.{h,cpp}`: unidaw presets (`<config>/presets/<Plugin>/`,
     plugin state base64 or ValueTree for built-in ones), named programs,
     Surge XT .fxp (patch from byte 60), u-he .h2p (`#pgm=` + text),
     .vstpreset (Comp/Cont chunks), DX7 cartridges for Dexed (one entry per
     voice; swap the cartridge in the state, unpack the voice itself into
     the edit buffer). Raw component states go into the XML shell of JUCE's
     host for VST3 (`VST3PluginState/IComponent`); after that the message
     loop runs briefly until the parameters have caught up
   - `Recipes.cpp` — recipe catalog (family recipes): `saveRecipe` reads
     modules with plugin state (`writePresetFile`), chains and edges from
     the loaded node edit (`routingState`) — not from the node actions,
     since setParameter/loadPreset/setWet are missing there — and turns
     them into op steps with placeholders (`$track`, `$p1`, `$recipe`, own
     ones like `$tempo`); with `track` also the modules that only this track
     feeds (parallel paths, sends), plus fader (`trackMix`) and automation
     (`setAutomation`, all points; from `version` 2 in beats `beat` from the
     start of the source section — `section` or the one where the
     automation starts; cropped with `section` —, version 1 in song time
     `time`); the same title updates the recipe (id and rating stay, status
     draft). `applyRecipe` plays them through `executeOp` in a new branch
     (not with `treeSettings autoBranch` off; auto-branch is off during it,
     rollback of the branch on failure, node action `applyRecipe`), beats
     from the start of the target section (`section`, otherwise the one
     under the playhead), fader of the recipe with volume/pan automation
     only on new tracks; `findRecipes` (words, kind, tags, plugin; checked,
     stars, successes first), `recipeInfo`, `rateRecipe` (use/rating;
     status checked moves it into the repo); `pluginInfo` names the recipes
     of a plugin (`recipesWithPlugin`)
   - `Library.cpp` — sample libraries (family media): `sampleLibraries`
     (add/remove folders, index state), `findSamples` (search through
     paths); the index is in `source/SampleLibrary.{h,cpp}` (per root in
     the background through `std::filesystem` — it follows no
     symlinks/junctions —, cached as a text file in `<config>/index/`;
     hidden and preview folders and AIFFs in the Ableton codec are left
     out). The kits under `dawd/kits/` are always there
     (`make_basic_kit.py` creates the kit "basic"); the built-in "Drum Kit"
     is a sampler with this kit (kit samples stay in the kit folder of the
     binary, absolute path in the edit; if it is no longer right after a
     move — other build, worktree gone, AppImage — `relinkKitSamples`
     (EngineHelpers) bends it to `kitsDirectory()` at load),
     `setSamples`/`listSamples` (Processing.cpp) fill sampler modules and
     copy foreign samples to `media/samples/`; velocity layers, round-robin
     and choke groups and attack/release per sample come from the engine
     patch `dawd/patches/tracktion-sampler-layers.patch` (SOUND properties
     only if set — old projects load unchanged)
     Search by sound: `source/SoundIndex.{h,cpp}` keeps per file CLAP
     vectors (one per 10 s window, at most 6), measured features
     (`source/SoundFeatures.{h,cpp}`: attack, punch, low share, brightness,
     pitch/vibrato by YIN, bpm for loops) and a category (path words,
     otherwise CLAP against category texts).
     `sampleLibraries {analyze}` builds it in the background: one manager
     thread, up to 8 workers with one ONNX session and one thread each
     (several small sessions use the cores better than one big one), nice
     19; incremental through size + modification time, every finished file
     is appended to `<config>/index/<hash>.sound` (an abort loses nothing,
     outdated records are cleaned up at the end of the run). `findSamples
     {text | like}` compares in memory (brute force). Folders without
     analysis (the license of the maker forbids data mining/AI):
     `sampleLibraries {noAnalysis | allowAnalysis}`, list in
     `<config>/libraries.json`; `SampleLibrary::items` leaves them out,
     `SoundIndex::forgetUnder` deletes their records (also at start),
     `loadReference` rejects a file in them as `like`. The same block
     applies to the analysis ops:
     `source/Origins.*` notes the origin of derived files
     (`.dawd-origins.json` in the folder of the file: copy in `setSamples`,
     decoded WAV, clip FX, trim copy, freeze, bounce, stems) and lists the
     material in the range (`soundingFiles`: audio clips, samples of the
     samplers under MIDI clips); `blockedFileError`/`checkMixLicence`
     (`ops/AnalysisSource.*`) check every analysis against the list —
     `loadAnalysisSource` (flag `ml` = the ML op also rejects the mix) plus
     the ops that load by themselves. `ctx.licenceNotes` collects hints of
     the measurements, `executeOp` puts them in the reply as
     `licenceNote`, the flow UI shows them in the status line. CLAP itself:
     `source/Clap.{h,cpp}` (log-mel like ClapFeatureExtractor, audio
     encoder int8, text encoder fp32, RoBERTa BPE tokenizer in C++), models
     through `tools/fetch_ml.sh`
   - `Automation.cpp` — automation over song time (family processing):
     `listAutomatable`, `automation`, `setAutomation`, `clearAutomation`,
     recording during playback (`automationRecord`)
   - `View.cpp` — state, transport, mix (mute/solo, volumeDb, pan)
   - `Audio.cpp` — audio settings (`audioSettings`): buffer size global
     (`audio.json` in the `--config` folder), rate and recording bit depth
     per song (`tree.json`, applied at open). Under JACK through
     `pw-metadata` `clock.force-rate`/`force-quantum` and reopening the
     device (JUCE reads rate and block only when opening); unidaw releases
     only what it set itself, everything at exit. Under ALSA only its own
     device setup (0 = start value). UI: the settings dialog at the wave
     button (`#audioBtn`, `renderAudioPop` in `flow.html`) — sections
     Audio, OSC, MIDI sync, Controllers (`#setAudio`, `#setOsc`,
     `#setMidiSync`, `#setControllers`) on one subgrid, each renderer
     (`renderOscRows`, `renderMidiSyncRows`, …) redraws only its own host;
     status values are labelled rows (`setStatus`).
     `midiSync {port?, mtc?, clock?}` (family session): MIDI Timecode and
     MIDI Clock out at one MIDI output — engine native
     (`MidiOutputDevice` sendTimecode/sendMidiClock, generators in the
     playback graph, which builds sync nodes only for ports that send, so
     the op restarts playback). Flags per port in the engine's
     `Settings.xml` (`--config`), one port at a time; no node action, no
     undo. MTC rate = timecode format of the edit (24 fps by default).
     `midiChase {port?}` (family session): MTC chase — the transport
     follows incoming MIDI Timecode at one MIDI input (engine native:
     `MidiTimecodeReader` of the input instance in the playback context;
     full frame = locate, quarter frames = play and follow, 100 ms without
     = stop). The engine keeps the source in the edit and sets the reader
     from it on every play; unidaw keeps it as a setting of this computer
     (`midi-chase.json` in `--config`) and puts it into every edit:
     `midiChaseApply` after every op (new edit after branch, checkout,
     undo, project switch) and in the 2 s housekeeping timer (the input
     shows up later). While chasing the playback graph is not released
     when idle. Refused against `midiSync` MTC on the same port (loop).
     Engine fixes: `tracktion-midi-timecode-source-id.patch` (the edit
     compared the stored device ID with the name, so no input ever read
     MTC) and `tracktion-midi-timecode-stop-timer.patch` (the stop timer
     was started from the MIDI thread — juce::Timer is not thread safe, the
     stop after the last quarter frame could get lost; now only the message
     thread touches it, and the watch lives with the input device, so a
     rescan of the MIDI devices that rebuilds the reader mid-chase does not
     lose the stop). No MIDI Clock in: the engine does not support it.
     `midiChase {test: {start?, seconds?} | false}`: built-in MTC source
     for trying chase without a device — its own `juce::MidiOutput` on the
     Midi Through loopback, sent on its own thread (full frame, 200 ms
     later quarter frames at 24 fps for `seconds`, then nothing), like
     `tools/mtc_send.py`. Only with a Midi Through port as chase input
     (only the loopback brings it back in); changes no setting (read
     without version). Flow UI: "Send test MTC" (`#midiChaseTestBtn`).
   - `Osc.cpp` — OSC remote control (family session): `oscSettings`
     {enabled?, port?, address?}; receiving and addresses in
     `source/Osc.{h,cpp}` (section "OSC remote control")
   - `Interface.cpp` — audio interface (family interface): hardware
     monitoring of the RME Fireface UC (`interfaceState`, `setInterface`,
     level meters `interfaceMeters`; `interfaceSim` only with
     `--interface-sim`). `source/Interface.{h,cpp}` reads and writes the
     ALSA mixer elements of the snd-usb-audio quirk (`~/dev/fireface-uc`)
     through alsa-lib — dB per step from the TLV of the driver, read once
     per plug-in — or a simulation with the same names, ranges and start
     values (test suite). The model derives outputs, sources and pairs from
     the control names ("<Ausgang> from <Quelle> Playback Volume",
     "<Ausgang> Mix Playback Volume"). Not part of the edit: no undo, no
     node action, no auto-branch; an error is checked before writing and
     changes nothing
4. **Domain** — `source/Dawd.h` (context, logger, edit/recording state),
   `source/TreeState.h` (song tree + node actions), `EngineHelpers.{h,cpp}`
   (tracks, lanes, sections, inserts, time ranges, auto-section),
   `Routing.{h,cpp}` (routing matrix: modules, edges, type rules,
   migration), `Automation.{h,cpp}` (target ids → engine parameters, units,
   write/read curves), `RecordSession.cpp` (end of recording, auto-section
   at stop, MIDI take render).
5. **Flow UI** — `ui/flow.html`, served under `GET /ui`. Deliberately
   without framework and build step: the daemon reads the file per request
   (path through `--ui`, default `ui/flow.html` next to the binary, see
   Data storage, Bundled resources) — UI changes need only a browser
   reload, no build and no restart.
   App layout: transport bar on top (play/loop/time, one
   record/monitor/insert for audio + MIDI, export — no mode switch, all
   controls are there in every node; the kind of a node comes from its
   actions, decision
   [2026-10-30-modus-umschalter-weg](docs/decisions/2026-10-30-modus-umschalter-weg.md)),
   song tree as a sidebar on the left, timeline in the middle (ruler =
   playhead, sections + bands, tracks with waveform/notes from `clipPeaks` — or, per audio track
   (button in the track header, kept per project in the browser), a
   spectrogram from `clipSpectrogram` that fills the clip and so zooms and
   scrolls with the timeline; its clips cannot be dragged (move/trim) while
   the spectrogram shows, the waveform view is the place to edit them,
   file drop, arm switch per track — `armTrack`, record takes all armed
   tracks in parallel; double click on a MIDI clip = `setMidiNotes`,
   delete with undo toast = `undoDelete`), dock at the bottom (input, piano
   roll, routing matrix — Simple, Complex and Mixer with channel strips per
   track, all on the same graph). Design tokens as CSS variables in
   `:root`. `applyNodeUi()` is the one place that sets all visibilities
   from node, action choice, + state and song state.
   Layout and views (release 0.3): components in a layout tree, views as
   JSON files in `dawd/views/` and `<config>/views/`, pop-out windows as
   the same page — concept `docs/ui-konzept-v0-3.md`, decision
   [2026-12-06-ui-layout-and-view-model](docs/decisions/2026-12-06-ui-layout-and-view-model.md).
   Built so far (steps 1 and 2 of the concept): the table `COMPONENTS` in
   `flow.html` (title, root, `needs`, `min`, `tip`); `renderLayout()`
   moves the roots into the areas of the layout tree and parks the rest in
   `#parking`; `shown(id)` answers for `applyNodeUi()` and the polls. Tabs
   and slim heads drag onto drop zones (left/right/top/bottom = new split,
   middle = tab), split handles resize down to `min` (in height the `min` of
   the open tab: an area is as tall as its open tab needs — Mixer with
   fader and value, Notes with two octaves — and lower again on another
   tab), × closes with Undo
   in the status line, the View menu (`#layoutBtn`) adds closed
   components. Sizes are weights in percent; `'auto'` = the
   natural height of the content (input strip); a handle next to an
   `'auto'` area resizes the nearest sized area behind it, so the strip
   keeps its height. Working copy in
   localStorage `unidaw.view` (view format, window `main`, `collapsed`:
   parts before/after the timeline hidden by `#sideBtn`/`#rightBtn`);
   the old keys `dawd.sideW`/`noside`/`noright`/`dockH`/`dockTab`/
   `dockFolded`/`iface` become it once. Routing and Mixer share
   `#processStrip` and stay in one area (`routingView()`). No op, no
   song undo. Test: `layout_flow` (`tests/layout_check.js`).
   Floating: everything that opens above the page goes through
   `floatPop` (popovers `#swatchPop`, `#stemDlg`, menus) or
   `floatDialog` (the three `wa-dialog`): head with title and × that
   drags, clamped into the window on open, drag, window resize and
   content resize (`ResizeObserver`), `max-height` with scrolling. A
   moved kind (`clip`, `tempo`, `export`, `menu:<button id>`,
   `dialog:<id>`, `plugincard` …) is remembered as fractions of the
   window in the working copy (`popovers` of window `main`); a double
   click on the head forgets it, Reset to saved puts back the spots of
   the saved view. The plugin
   card floats when its head is dragged (`floatCard`, still a child of
   `#routing`, so it hides with that panel). Test: `popover_flow`
   (`tests/popover_check.js`).
   Views (step 3): ops `listViews`, `getView`, `saveView`, `renameView`,
   `deleteView` (`ops/Views.cpp`, family session, no guard, no version,
   no node action, no undo). Built-in views are the files in
   `dawd/views/` (bundled resource like `guides/`, read-only; `arrange.json`
   is the default arrangement), own views `<config>/views/<name>.json`
   (`name` = `[a-z0-9-]`, the address; `title` is what the user reads).
   The View menu (`#layoutBtn`, name of the active view and a dot for
   unsaved changes) lists the views and has Save (built-in: asks for a
   name, a copy), Save as…, Rename…, Delete… (Undo in the status line),
   Reset to saved and "Add component"; Ctrl+Shift+S saves. A view keeps
   its floating panels (`floating` of window `main`). The working
   copy `unidaw.view` carries `name` of the active view; switching keeps
   the changed working copy of the view you leave in
   `unidaw.viewCopies` until Reset to saved. A fresh browser profile
   takes `arrange.json`; the old layout keys still become a working copy
   of Arrange. Test: `views_flow` (`tests/views_check.js`, own instance,
   restart).
   Built-in views (step 6): `arrange`, `mix`, `analyze`, `record`,
   `produce` ("Produce with the agent") in `dawd/views/`; `listViews`
   sorts them by their field `order` (Arrange first), then by name. A
   new built-in view = a file with a free `order`, only component ids of
   `COMPONENTS`, each once. Their top level is a row with the timeline in
   the main column (or a column of full-width areas), so the phone shows
   the main column alone. Test: `standard_views_flow`
   (`tests/standard_views_check.js`, test project and guide
   `standard-views`).
   Colour scheme per view (decision
   [2026-12-08-colour-scheme-per-view](docs/decisions/2026-12-08-colour-scheme-per-view.md)):
   field `color` of the view, one of `VIEW_COLORS` (violet, blue, teal,
   green, amber, rose; `viewColors` in `ops/Views.cpp` checks it,
   `listViews` names it). `data-scheme` on the html element sets
   `--accent`/`--accent-strong`; the surfaces mix in 5 % of the accent,
   the top bar has a stripe in it. `viewColor` = chosen in the working
   copy (null = the saved one); a different colour counts as unsaved.
   Main sends `scheme` to its pop-out windows. The View menu has the
   swatches ("Colour of this view") and a dot per view. Test:
   `view_colors_flow` (`tests/view_colors_check.js`, test project and
   guide `view-colours`).
   Top bar groups per view (concept 3.1/5.1): field `topbar` of window
   `main`, a list of `TOPBAR_GROUPS` (project, transport, record,
   export, settings, help; `topbarGroups` in `ops/Views.cpp` checks it;
   missing = all). The built-in Record view has `["transport",
   "record"]`. `viewTopbar` = the groups of the working copy (null =
   all); a change counts as unsaved. `fitTopbar` hides the controls of
   the other groups (`TB_GROUP_CONTROLS`) before it folds for room, they
   are entries of the ⋯ menu (`TB_MENU`), so guides and settings stay
   reachable; View menu, search and the panel buttons always stay.
   Pop-out windows keep the whole bar. The View menu turns groups on and
   off ("Top bar of this view"). Test: `view_topbar_flow`
   (`tests/view_topbar_check.js`, test project and guide `view-topbar`).
   Floating panels (concept 4.2/4.3): a tab or slim head dropped outside
   every area (top bar, status line, a floating panel, outside the window)
   or ⧉ in an area head makes the component a panel above the layout
   (`#layFloat`, `.larea.lfloat`, below popovers, menus and the guide box).
   `layoutFloating` = `floating: [{component, x, y, w, h}]` of window
   `main`, fractions of the window, last = on top (a click brings a panel
   up). The head moves it, the corner (`.lfgrip`) resizes it; both stay
   inside the window below the top bar and at least at `min` (+ head);
   a smaller window shrinks it along, the saved fractions stay. Its head
   dropped onto the head of an area docks it there as a tab, ⇲ docks it
   into the largest area, × closes it with Undo. A floating component is
   not in the tree (`layoutNormalize` drops it there); Routing and Mixer
   float together as one panel with both tabs (`floatOf`). The last
   component of the tree cannot float. Test: `floating_panel_flow`
   (`tests/floating_panel_check.js`).
   Pop-out windows (step 5, concept 4.4): `/ui?window=<id>` is the same
   page with the layout of that window (`WIN`, `IS_POP`; body class
   `popout` hides the View menu and the side buttons). ↗ (`.lpopbtn`) in an
   area head of main moves the open component (Routing and Mixer together)
   into a new window `w<N>` (`popOutComponent`, `window.open` with the
   size of its area, Undo in the status line); in a pop-out the same button
   is ⇱ and sends it back (`popBack`; the last one closes the window). The
   main window owns the view: `popWins` = the other entries of `windows[]`
   (`id`, `layout`, `floating`, `popovers`, `bounds`, `screen`) in the
   working copy and the saved view; a component is in one window only
   (`layoutNormalize` leaves out `popComponents()`, `popParse` tidies the
   pop-outs of a file). Between the windows a `BroadcastChannel`
   (`unidaw-ui-<port>`): a pop-out says `here` on load and on `hello` of a
   (re)loaded main, sends its entry (`win`) on every layout change and its
   bounds once a second when it moved (it also writes its entry into the
   working copy itself, so main may be closed), `dock` for ⇱ and `closed`
   when it unloads — main docks its components into its largest area
   unless a reloaded pop-out says `here` again within 1.5 s. Main sends
   `close`/`set` when the view switches or resets. `select` carries the
   selection (track, MIDI track, section, clip, zoom `pps`, follow) — sent
   from `applyNodeUi()`, `zoomBy` and `toggleFollow` when it changed.
   Song state comes from the daemon in every window (own polls). A view
   whose pop-outs are not open shows `#popBar` ("This view uses … —
   Open · Move here"), because browsers open a window only after a click;
   Open opens all that the browser lets through, the rest on the next
   click. Screen: where the Window Management API is granted
   (`window-management`; ↗ asks once), a pop-out stores `screen` (label
   and bounds of its screen) and moves back onto the screen with that
   label on load; otherwise only `bounds` (absolute, the browser keeps
   them on a screen it has). Checked in headless Chromium (one screen):
   `window.open` after a click, `BroadcastChannel`, bounds; the placement
   on a second screen is not covered by a test. The guide box shows in a
   pop-out only while it holds the target; main then says the control is
   in another window. Popovers and dialogs open in the window whose
   control opened them; their spots are kept per window (`popovers` of
   that window). Test: `popout_flow` (`tests/popout_check.js`).
   Keyboard between the areas (UX review v0.3, finding 15): F6 / Shift+F6
   jumps to the next / previous area — the top bar, the open areas of the
   layout (`#layRoot .larea`, folded ones left out) and the floating
   panels, in that order (`kbdAreas`, `jumpArea`); also out of a text
   field. The area takes the focus itself (`tabindex=-1` only until it
   loses it, ring `.larea:focus-visible`, `aria-label` = title of the open
   component), Tab goes on to its first control. The timeline lands on its
   grid instead: sections and clips are one grid with a single tab stop
   (`kbdTabStop` at the end of `renderLinear`: the element last focused,
   else the selected clip, the selected section, the first section). The
   arrow keys select the neighbour like a click (`kbdMove`/`kbdPick`;
   left/right in the row, up/down the element of the row above/below at
   the start of this one, the section row on top; a section also sets the
   loop range), a rebuild of the timeline keeps the focus, Enter opens the
   ± popover of a clip or the tempo popover of a section (`kbdEnter`).
   The mouse does not break it: a click on a clip or section focuses it
   (`kbdFocus` — the drag handler cancels the focus of the click), and
   with the focus on the page or in the guide box (`kbdLoose`: after Space,
   a closed popover, a click on Next) the arrow keys go on from the tab
   stop of the grid.
   Tooltips of clips, sections and area tabs name the keys. Test:
   `keyboard_areas_flow` (`tests/keyboard_areas_check.js`, test project
   and guide `keyboard-areas`).

## Data storage

Project folder (through `treeSeed`/`treeOpen`):

- `tree.json` — tree state, schema v3: nodes with `note`/`noteUpdated`
  (note, `treeNote` — tree data like the label, no undo) and `actions[]`
  (`kind` collect|select|process, `op`, `params`, `file`). The loader
  migrates v1/v2 files (old kinds mapped by the op).
- `node-<id>.tracktionedit` — the edit state of the node.
- `node-<id>.base.tracktionedit` — snapshot at creation (`treeReset`
  restores it).
- `media/` — uploaded files (`/upload`), rendered clip files
  (`<Clip>-warp.wav` from `warpClip`, `<Clip>-fx.wav` from `processClip`,
  32-bit float).
- If a media file is missing (deleted, moved, cleaned up by `treeCompact`),
  the project still loads: `state` marks the clip (`missing`,
  `missingFile`) and names all missing files (`missingFiles`: clips, freeze
  audio, sampler samples), `treeOpen` too. `runRender`
  (`ops/Processing.cpp`) rejects every offline render that would read a
  missing file (tracks, `allowedClips`, time range; `missingMedia` in
  `EngineHelpers`) — otherwise the engine waits 5 s per block
  (`docs/engine-bewertung.md`). Samplers load into memory and keep
  rendering (missing key silent, `listSamples` shows `missing`).
- `bounces/` — mix bounces from `bounceNode` (`node-<id>.wav`, 32-bit
  float, rate of the device), file of the collect action of the bounce
  node.
- `interface.json` — monitor mix of the audio interface for this song
  (matrix crosspoints and faders as steps, `device`). Input gains/switches
  and output levels belong to the device: the knob on the front also sets
  them (the driver reports it), a song should not overwrite the headphone
  volume; older files with these values are loaded without them.
  `setInterface` writes it after every change (`save` takes the device as
  it is); `treeOpen`/`treeSeed` and plugging in (timer every 2 s, USB
  device number as identifier) load it onto the device, only differing
  values. Without the file the device stays as it is. Applies per project,
  not per node — the headphone mix belongs to the recording situation, not
  to a variant.
- `windows.json` — position of the plugin windows per module id
  (`{"p3": {x, y}}`, `pluginWindow`). Applies per project, not per node,
  and is not part of the edit: window position is workplace, not a sound
  decision.
- Take WAVs (record stop) — audio next to the edit, the MIDI take render
  likewise in the project folder (not in the CWD of the daemon).

User settings (`--config`, default `~/.config/unidaw`; if only the folder from
before the name unidaw exists, `~/.config/dawd`): `libraries.json`
(registered sample folders), `index/` (file index per folder), `osc.json`
(OSC remote control: enabled, address, port, allow), `presets/`, `recipes/`
(recipe drafts) and the engine settings `Settings.xml` (audio device,
device type, MIDI; `DawdPropertyStorage` in `Dawd.cpp`). The test suite and
the measuring tools pass their own folders — no instance shares the engine
settings of another (a JACK trial run from another branch took the device
from everyone on 2026-10-16). unidaw finds plugins without a stored list
(folder scan at `listPlugins` and an unknown name; per plugin file the
result stays until the process ends, only new or changed files are scanned
again — the full scan held the message thread for 12–15 s).

Plugin knowledge (`dawd/plugin-profiles/`, in the repo, read at run time):
`coreset.json` (core set with category/purpose — listPlugins), profiles
`<format>-<uid>.json` (effect per parameter, `tools/profile_plugin.py` —
pluginInfo/listParameters), preset catalogs `<format>-<uid>-presets.json`
(class and sound words per preset, `tools/profile_presets.py`, change
thresholds without rendering again: `--reclassify` — findPresets, search
words → class/sound word through `presetSynonyms()` in `ops/Presets.cpp`;
per preset also the CLAP vector for findPresets `text`/`like`), sound
catalogs `<format>-<uid>-sounds.json` (explored sounds: base preset +
changed parameters, features, vector — `tools/explore_sounds.py`,
findPresets with kind "sound", loadPreset `sound`) and short notes
`notes/<format>-<uid>.md`. The tools start unidaw with `--no-audio` under
bwrap, on free ports from 7700 (74xx belongs to the suites). Vectors are
stored as base64 of 512 int8 in the JSON (`clap::encode`/`decode`);
`analyze {file, embed}` returns them.

Recipes: checked ones in the repo under `recipes/<kind>/<id>/`
(`--recipes`, default `recipes` next to the binary, see below; the suite
passes its own folder), drafts and rejected ones under
`<config>/recipes/<kind>/<id>/` — per recipe `recipe.json` and
`state/<ref>.dawdpreset`. `tools/recipes.py index` creates
`recipes/README.md` and per recipe `recipe.md`, `freeze` keeps the catalog
state in the run folder before a field test (`recipes-version.json`). In
the flow UI: recipes strip (Process) with search and filters
(`findRecipes`), details (`recipeInfo`), stars, feedback, release
(`rateRecipe`) and apply (`applyRecipe`); the recipe button on the current
node and "Save…" in the strip save the node (`saveRecipe`).

Run directory (daemon start): `events.jsonl` — one entry per command and
line (seq, ts, op, params, result; one line per reply like all replies,
since 2026-10-19 — before that indented over many lines and twice as
large). The display polls (`position`, `inputLevel`, `levels`) are not
logged; `jobStatus {wait}` polls internally every 100 ms and logs only the
last reply (with `wait`, marker `waitPoll`/`waitLast` from `main.cpp`). With
`--session session.json` the session file is there too (`{dir}` = open
project folder, empty after `treeClose`).

Bundled resources (`ui`, `kits`, `models`, `plugin-profiles`, `recipes`):
unidaw finds them relative to the binary, never through a path into the
source folder (`source/Resources.*`, `resourceDir`). Order: `<bin>/<name>`
(build folder — CMake creates links there into the source folder, UI
changes keep working with a reload; portable folder), then
`<bin>/../share/unidaw/<name>` (installation, AppImage), then
`${XDG_DATA_HOME:-~/.local/share}/dawd/<name>` (user folder, e.g. the
models that do not come with it). If a folder is missing everywhere, the
user folder applies. JUCE resolves links to the binary to the real place.
`--ui` and `--recipes` override this for development and the suite.

Starter `dawd/launcher/unidaw-start` (in the build folder as a link next to
the binary): starts unidaw if nobody answers on the port (`--port`, default
7400), in its own session with run folder
`${XDG_STATE_HOME:-~/.local/state}/dawd/<port>` (`events.jsonl`,
`session.json`, `unidaw.err`), and opens `/ui` in the browser (`--no-open`
leaves that out; arguments after `--` go to unidaw). It looks for unidaw
next to itself, then in the `PATH`; `UNIDAW_BIN` overrides. Test:
`resources_relocated_flow`. `--foreground` keeps unidaw in the foreground
and ends with it (Ctrl+C ends both) — the AppImage needs this, its file
system disappears with the starter. Next to it
`dawd/launcher/unidaw-fetch-models`: downloads the models with license and
checksum into the user folder. AppImage (structure, building, checking):
`docs/appimage.md`.

## Crash protection

- **Autosave**: after every successful mutating op (except `play`, which
  does not change the edit) `executeOp` schedules a save of the current
  node edit (bundled, ~0.4 s after the last mutation, postponed during a
  recording). A crash — e.g. through a plugin that runs in-process — loses
  at most this window.
- **Clean exit**: `quit`, SIGTERM and SIGINT write a pending autosave at
  once (the signal only sets a flag, a timer ends the dispatch loop).
- **Restore**: with `--session <file>` the file follows the open project;
  at start unidaw opens it again as its first command (`treeOpen` with
  `restored: true` in the event log). Without the flag (test suite) unidaw
  remembers nothing.
- The developer service restarts with `Restart=on-failure` (tools).
- Plugin isolation: third-party plugins go into their own processes
  (decision `docs/decisions/2026-10-25-plugin-sandboxing.md`, option C).
  If a host crashes or hangs, unidaw reloads the plugin with the last state
  (block list against loops); the plugin scan runs in a child process. On by
  default since phase 3, `UNIDAW_PLUGIN_SANDBOX=0` switches it off —
  section Plugin sandbox.

## Node actions (the core model)

Every node collects actions as records:
`{kind: collect|select|process, op, params, file, created}`.

- `acted` is derived (actions exist), and so is the take data for the +
  button (`takeType`, `takeSection`, `takeTrack` from the last collect
  action except an auto-section — the take type travels in its params),
  `actedBy`/`actionFile` (first action) and `hasFavorites` (favorited
  material).
- The three kinds: **collect** = bring material in (`addSection`,
  `updateSection`, `moveSection`, `addMarker`, `updateMarker`, record stop,
  `addClip`, `addMidiClip`),
  **select** = favorites (`favoriteClip`, `favoriteSection` — they are on
  the node as select actions), **process** = editing (`deleteClip`,
  `trimClip`, `moveClip`, `addPlugin`, `removePlugin`, `connect`,
  `disconnect`, `freezeTrack`, `flattenTrack`, `processClip`, `compLane`,
  `createGroup`, `setGroup`, `removeGroup`) and fine tuning
  (`setParameter`, `loadPreset`, `setPluginFile`, `setWet`, `setEdge`,
  `trackMix`, `groupMix`, `pluginWindow` when closing after a change in the
  editor — one action per module/track/group, merged; decision 2026-10-18).
  Exception solo and mute (decision 2026-10-20): a `trackMix` with only
  `solo`/`mute` is a listening aid — no action, no auto-branch (it reloaded
  the edit and stopped playback), no undo step, no autosave. unidaw
  remembers the saved mute value per track (`ctx.savedMute`, valid only for
  the open edit); `saveCurrentEdit` and undo snapshots write it instead of
  the listening value and leave out `solo` (`saveCurrentEdit` then as a
  cleaned copy of the edit state in one step, `XmlElement::writeTo` by
  rename — never with solo on the disk first), renders and `peak` switch
  both off for their duration (`ScopedListeningOff`). Lane choice
  (`laneActive`, `activateLane`) sets mute as structure and forgets the
  listening value of the group (`forgetLaneListening`). `deleteSection`
  (process, decision 2026-10-15) deletes a section with its time range on
  the current node (clips over its borders are cut there), undo brings it
  back; material that is not favorited project-wide is thrown out by
  `treeCompact` (no node action).
- Compacting (`treeCompact`): nodes stay if they are a seed, a node
  favorite, a node with material favorites or an ancestor of one — the
  others are removed with their edit files. In nodes with material
  favorites (without node favorite, which protects everything) it removes
  clips that are not favorited (except those that touch a favorited
  section), sections without favorite that no remaining clip touches
  (decision 2026-10-24: a clip protected only by a favorited section also
  keeps it, no cutting; with its time range like `deleteSection`, no gaps:
  the rest moves up) and tracks without a remaining clip and without a
  remaining lane. It skips frozen tracks (decision 2026-10-24): their clips
  and lanes stay, otherwise the frozen audio would no longer fit; if a
  section falls, the time cuts clips and frozen audio the same way. Track
  indexes in the actions are updated. Base snapshots and media files stay —
  except warp and clip FX files (`media/<name>-warp<n>.wav` from
  `warpClip`, `media/<Clip>-fx<n>.wav` from `processClip`) whose name is
  then no longer in any string (the original of a processed clip,
  `DAWDFX`/`ORIGINAL`, is also a reference): remaining edit files with base
  snapshots and every other `*tracktionedit*` in the project folder,
  trimmed edits without their falling material, `tree.json`. The undo
  history does not count, `treeCompact` deletes it. Preview and run name
  the files (`removeFiles`); substring hits and unreadable files keep a file
  when in doubt (2026-10-26).
- Branch needs an action on the node (`acted`); `treeReset` clears them.
- **The tree builds itself from the actions (auto-branch).** `executeOp`
  knows the kind of every op in advance (`actionKindOf` in
  `OpRegistry.cpp`; `record` only at the start, `createTrack` only with an
  instrument) and its **focus** (`focusOf`): `t<i>` = the group track it
  works on (notes, clips, levels, modules of its chain — a module belongs
  to the track that is the only one reaching it), `song` = sections, master
  chain, modules of several tracks, `new` = a track that does not exist
  yet. If the current node is acted and the kind differs (that of its first
  action) or the focus differs (`TreeNode::focus`, set by its first
  action), `executeOp` creates a child node before the handler
  (`treeBranch`, label "<track>: Notes|Sound|Mix" or "Song:
  Arrangement|Sound|Mix", decision 2026-10-18 after field test 1d: one node
  held 24 actions over all tracks) and runs the op there; the reply carries
  `autoNode` {node, parent, kind, label}. If the op fails, the empty child
  node is removed again (`treeDelete`). A loose edit (`newEdit`) has no
  tree: `newEdit` closes an open tree first like `treeClose` (reply with
  `treeClosed`), otherwise the actions of the new song would land in the
  log of the open node (2026-11-26). Clip editing in a collect node
  (`isArrangementEdit`: duplicateClip, splitClip, trimClip, moveClip,
  setMidiNotes, setClip, stretchClip, warpClip, loopClip, deleteClip,
  deleteSection, deleteMarker) counts as arranging and stays in the node
  (field test 1). Conversely, a node made of only clip edits takes a
  following `addClip`/`addMidiClip` of the same track (replacing a clip =
  one node). **Mix level** (`isMixEdit`: `trackMix` with volumeDb/pan,
  `setClip` with only gainDb): focus `song`, label "Song: Mix" — levels of
  several tracks are one step, also in a batch; only in the sound node of
  the same track (first action process, no clip edit) a fader value stays
  there. The freeze guard still checks the track (`focusOf`). `treeNote`
  that replaces another note reports `replaced` (field test 2/3). Can be
  switched off per project: `treeSettings {autoBranch}` (in `tree.json`).
  Existing mixed nodes stay as they are.
- **Instrument in collect:** `createTrack {type: midi, instrument}` and
  `pickInstrument {track, instrument}` wire track → instrument → main and
  book a collect action — making material audible is part of bringing it
  in, not a change of kind. `addPlugin {name: <instrument>, track}` on a
  MIDI track without a path to main wires the same way (track →
  instrument → main or the master chain), but books a process action.
- Rules for favorite paths and termination: older decision
  `decision.2026-10-11-song-baum-fuer-dawd-seed-pfad-favoriten-teilbaum-terminierung`
  (list in `docs/decisions/README.md`).

Recording/insert conventions (they are in the decisions of 2026-10-12; the
limit to the section was replaced by
`docs/decisions/2026-10-24-sections-als-zeitbereiche.md`):

- A section is required, but it is only the starting point: the recording
  begins at its start and runs until stop (no punch, no auto-stop), inserts
  keep their whole length. If a take or insert reaches past the last
  section, an auto-section is created (section "Sections as time ranges").
- With assigned inputs (`assignInput`) ONE record takes all tracks with an
  assignment at the same time (multi-track record); without an assignment
  the fallback applies (default device, one take, `type`/`track` param).
- Every recording becomes its own lane of the target track (track 2 → track
  2.1, 2.2 …), which runs through its routing. `addClip`/`addMidiClip` go
  into the playing (or named) lane if there is room; a new lane only for
  the first clip, for a different type or with `newLane: true` (take; the
  flow UI passes it for insert); overlap is an error that names the clip
  ([decision](docs/decisions/2026-10-29-ueberlappung-fehler.md)). The group
  track stays an empty bus — seed audio keeps playing. The assignment
  (assignInput) stays on the target track after the take.
- Only one lane per group plays (`laneActive`); the lane inherits the track
  type of the group (`dawdType` on the track, audio | midi). A different
  lane per time range: the comp (section "Comping").

## Plugin windows

`pluginWindow` {plugin, open?, x?, y?} (toggles without `open`) shows the
own interface of a third-party plugin (VST3/LV2 editor) in a native window;
`routing.plugins[].window` says which ones are open. Built-in plugins
(4OSC, sampler, limiter …) have no editor — they run through
`listParameters`/`setParameter` (error `no editor: …`).

- The window hangs on the engine: `te::Plugin::windowState` holds it,
  `HeadlessUIBehaviour::createPluginWindow` builds it through the factory
  in `source/PluginWindows.cpp`. The engine closes it before the plugin
  goes (removePlugin, edit change, exit) — no editor points at a deleted
  plugin.
- An edit change in the same project (auto-branch, checkout, undo —
  `loadNodeEdit`) opens the windows of the modules that still exist again
  in the new edit; `treeClose`/`treeOpen` close them.
- Position per module in `windows.json` (data storage); `x`/`y` place the
  window, moving it on the desktop remembers the position, when closing it
  lands in the file. `x`/`y` are the top left corner of the whole window
  including the title bar of the desktop — this is how the window manager
  places a new window (before, it moved down by the title bar on every
  open).
- Opening and closing without a change are not part of the song: read-only
  in the registry (no version), no undo, no node action, no auto-branch.
- Changes in the editor are a node action (decision
  `docs/decisions/2026-10-24-plugin-fenster-als-aktion.md`): when opening,
  unidaw remembers the state of the plugin (chunk, `openedState`); if it
  differs on closing, `executeOp` counts the closing as a mutation — merged
  process action `pluginWindow` on the node, version, undo, auto-branch as
  with `setParameter`, reply `changed: true`. Because the change is already
  in the plugin when closing, before snapshot and auto-branch `executeOp`
  puts the state from opening back into the plugin and remembers the new
  one (`beginPluginWindowChange`); the handler sets it in the (maybe new)
  edit again — this way the parent node gets the old state, the child node
  gets the change, and undo brings the old one back. Auto-branch applies
  only on closing. An op with a node action on the module (`setParameter`,
  `loadPreset`, automation …) books itself: after it the comparison starts
  again (`pluginWindowSettled`). An edit change (auto-branch of another op,
  checkout, undo) reopens the window and takes the state there as the new
  start.
- Closing through the title bar of the window takes the same way:
  `EditorWindow::closeButtonPressed` calls `executeOp` with `pluginWindow
  {open: false}` (afterwards, through `callAsync`) — so action, auto-branch,
  undo and version are right, the event log shows the closing, and the UI
  sees the new version.
- Display: JUCE draws through X11 (under Wayland XWayland) and needs
  `DISPLAY` (the service `unidaw-7400` gets it through `-E DISPLAY=:0`).
  Without `DISPLAY` the op reports `no display: …` — with an empty
  `DISPLAY` JUCE would silently take `:0`, unidaw does not. `--window-sim`
  replaces the window with a component without a desktop window (test
  suite; the suite also empties `DISPLAY` for all instances).
  `pluginWindowSim` {plugin, param, value 0..1} turns a knob there like the
  editor (only with `--window-sim`, like `interfaceSim`).
- X errors (`source/XErrors.cpp`): JUCE sets its X error handler only for a
  `JUCEApplication` (`isStandaloneApp()` in `juce_XWindowSystem_linux.cpp`);
  unidaw starts with `ScopedJuceInitialiser_GUI`, and without its own
  handler every X error ended the process (Xlib: exit 1). `main` calls
  `installXErrorHandler` right after the initialiser — it applies to
  unidaw, plugin host and scan child. With `DISPLAY` it loads libX11
  through JUCE's `X11Symbols` (`JUCE_GUI_BASICS_INCLUDE_XHEADERS`, like
  `juce_gui_extra`; nothing newly linked), calls `XInitThreads` and sets the
  handler, as JUCE does for an app. The handler logs
  `[x11 <pid>] X error: <error> (code n), request <request> (m), ignored`
  — the same error at the 1st, 10th, 100th … time — and lets the call fail
  (JUCE checks the result, e.g. `isHidden`). Without `DISPLAY` it does
  nothing. IO errors (connection to the X server lost) stay with the Xlib
  default (message, exit 1): JUCE does not reconnect and also ends an app;
  the service restarts (`Restart=on-failure`).
- Left-over X events (`dispatchQueuedXEvents`, also `XErrors.cpp`): JUCE
  handles X events only when the connection becomes readable. A request
  with an answer from outside (`isWindowShowing` at every op `pluginWindow`)
  reads a ConfigureNotify into the queue of Xlib too — then it stayed
  there, JUCE kept the old position (position off by the frame, test under
  load 2026-10-30). So `NativeEditorWindow` checks every 50 ms
  (`XEventsQueued` without a server request) and hands what is left to
  JUCE's callback of the X connection.
- Plugin sandbox (section below, phase 2): the window belongs to the host
  process of the plugin. The op and the functions in `PluginWindows.h`
  (module id in, error text out) stay; for a proxy `createPluginWindow`
  builds a `RemoteWindow` instead of `EditorWindow` (component without a
  desktop window, like the simulation), which lets the host open, move and
  close the window. The host uses the same position logic
  (`NativeEditorWindow`, pulled out of `EditorWindow`: position including
  title bar) and reports position and click on close through the shared
  memory; `RemoteWindow` carries both over (`windows.json`, op
  `pluginWindow {open: false}` like `closeButtonPressed`). `--window-sim`
  stays in unidaw (`SimWindow`); `pluginWindowSim` then turns the knob in
  the host, the change comes through the way back. If the host dies, the
  window in unidaw closes (without action; changes in the editor since the
  last read state are lost with the host) and does not open again by itself.

## Plugin sandbox

Third-party plugins in their own processes (decision
`docs/decisions/2026-10-25-plugin-sandboxing.md`, concept and measurements
`docs/plugin-sandboxing.md`). State: **phase 4**, VST3 and LV2, on by
default.

- **Switch:** on by default (after phase 3, per decision). The environment
  variable `UNIDAW_PLUGIN_SANDBOX=0` at start (service: `Environment=`)
  switches it off: then unidaw does not replace the engine factory and
  the plugins run in-process as before the sandbox; the scan stays in the
  child process (below), so a plugin that hangs or crashes on load holds
  up neither `listPlugins` nor unidaw (test `plugin_scan_no_sandbox_flow`). An environment
  variable instead of a setting: an emergency exit for the whole daemon, no
  state in `--config` that migrates to other instances. The grouping per
  plugin, in contrast, is a setting (below). The suite tests both
  (`UNIDAW_PLUGIN_SANDBOX=0` for the suite instance); it loads references
  "without sandbox" in-process with `pluginHosting dawd`.
- **Hook without engine patch:** `installPluginSandbox` replaces
  `PluginManager::createPluginInstance`. VST3 and LV2 (since phase 4) →
  `RemotePluginInstance` (proxy, `source/PluginSandbox.cpp`), built-in
  plugins as before. For the engine it stays a `te::ExternalPlugin` with
  the same `PluginDescription`: parameter ids (index), automation, edit
  file, undo, recipes, presets see no difference.
- **Host process:** the same binary, `unidaw --plugin-host <socket-fd>
  --parent <pid>` (`source/PluginHost.cpp`) — same JUCE patches (also the
  run loop for VST3 editors, Diva), same state blobs, same X error handler
  (section "Plugin windows"). Started with `posix_spawn`, only one socket
  (SOCK_SEQPACKET) as fd 3 (all other fds closed). For each instance unidaw
  sends a memfd over the socket (SCM_RIGHTS); the host creates an instance
  for it with its own control and RT thread (both read their start counter
  before they start — 0a6b1d1), the message thread is shared. Op `quit`
  removes only the instance; the process ends when unidaw closes the socket
  (last instance gone; otherwise SIGKILL after 2 s) or unidaw is gone
  (parent PID checked every 0.5 s).
- **Grouping** (phase 3): key instance → process per plugin (format, name,
  uid). `plugin` (default): all instances of a plugin in one process;
  `single`: one per instance; `dawd`: in the process of unidaw. Op
  `pluginHosting {plugin, mode?}` (module id in, applies to all modules of
  this plugin), file `<config>/plugin-hosting.json` (only deviations),
  `routing.plugins[].hosting`. Applies to instances created afterwards
  (open project, node change, undo); a restart after a crash takes
  `single`/`plugin` from the setting, `dawd` only at the next load.
- **Memory per instance:** one memfd (`source/PluginSandboxShared.h`,
  version 4, not in `/dev/shm`, nothing to clean up).
  - RT channel, synchronous in the same block: unidaw writes audio (in
    place, up to 32 channels × 8192 frames, larger blocks in parts), MIDI,
    playhead (`PositionInfo`), flags (nonRealtime, bypass, reset), counts
    up `rtRequest` (futex); the RT thread of the host (SCHED_FIFO with
    `TRACKTION_RT_PRIORITY`) computes and reports `rtDone`. No additional
    latency; the proxy reports the latency of the plugin to the engine as
    before (`setLatencySamples`).
  - Parameters unidaw → host: value and counter per parameter, from any
    thread without a message. The host takes changed values before every
    block and before state/text/info and writes the taken counter back
    (`paramApplied`).
  - Way back host → unidaw (phase 2): an `AudioProcessorListener` on the
    plugin in the host writes what the plugin reports itself — values from
    the editor or from the block (VST3 output parameters), gestures
    (counter begin/end), new names/programs (`infoSeq`) — and counts up
    `hostEvents`. The proxy picks this up on the message thread
    (`syncFromHost`): before every op (`executeOp` →
    `syncSandboxedPlugins`), at the state for the window comparison and
    otherwise by timer every 50 ms. Values go to the listeners as
    in-process (`ExternalAutomatableParameter`, `ProcessorChangedManager`),
    gestures as `begin/endChangeGesture`. A value that unidaw set and the
    host has not taken yet (`paramSeq ≠ paramApplied`) wins — the host takes
    it right away, like automation in-process. Every report carries the
    unidaw value that the host had already taken at that time (`outBase`,
    phase 4); if unidaw has set a new value since, the report is outdated
    and is dropped (LV2 reports all values from the ports at
    `prepare`/`setState`, before the host takes the open unidaw value — the
    value would otherwise jump back). After `infoSeq` the proxy fetches
    names, units, values, programs (op `info`) and calls `updateHostDisplay`
    on a change (the engine reads again; Surge XT Effects renames its
    parameters after the first block). With `syncController` the host first
    aligns the VST3 controller with the component
    (`syncPluginParameters`; why: `docs/engine-bewertung.md`, VST3 with
    dynamic parameters).
  - Window: the host reports the position including title bar and clicks on
    close (counter); `RemoteWindow` in `PluginWindows.cpp` polls this every
    100 ms.
  - Control channel (futex, JSON + blob, from any unidaw thread except the
    audio thread): `load`, `prepare`, `release`, `getState`, `setState`,
    `setProgram`, `getText`, `getValueForText`, `info`, `setProgramName`,
    `setLayout` (check/apply), `hasEditor`, `openWindow`, `moveWindow`,
    `closeWindow`, `editParam` (only `--window-sim`), `quit`; in the host on
    the message thread (VST3 demands it). `hasEditor` asks only when unidaw
    wants to open a window (after the check for a display): JUCE creates a
    VST3 view for it, and LSP ends the process without a display.
- **Bus layout:** `isBusesLayoutSupported` asks the host,
  `processorLayoutsChanged` applies the new layout there (the engine
  releases the plugin before and prepares it again after). This way a layout
  from the edit file (e.g. sidechain bus off) works as in-process.
- **LV2** (phase 4): the same ways as VST3. The JUCE patches `juce-lv2-*`
  work in the host (same binary). In addition:
  - Once per process the host loads all LV2 classes
    (`searchPathsForPlugins`, like the scan child) — otherwise the
    description of the instance says category "Plugin", `isInstrument`
    false, and the engine takes it over (`ExternalPlugin::initialise` →
    `isSynth`).
  - Values that only a block brings to the plugin (patch parameters, values
    without a graph): `passPendingValuesToPlugin` (patch
    `tracktion-flush-pending-values`) gives the proxy 1 sample from the
    message thread. Such a block waits like a heavy call (10 s instead of
    one block) and afterwards takes at once what the plugin reported in it
    (`syncFromHost`) — in-process these reports go to the listeners inside
    the block itself.
  - Editor queue: an open LV2 editor in the host queues its changes for the
    next block; the engine counts only its own editors
    (`numOpenEditors`). So before every op and every 100 ms
    (`RemoteWindow`) `markLv2EditorPending` sets `markValuesPending` — saving
    without a graph then gives 1 sample as in-process.
  - Restart after a crash: after `setState` and `prepare` 1 sample in the
    new host, before the audio thread takes it — LV2 reports restored patch
    parameters only from a block (otherwise unidaw showed the default values
    afterwards).
- **Deadlines** (phase 3):
  - Control channel: `load` 60 s; heavy calls (`prepare`, `release`, state,
    program, apply layout, window open/close) 10 s, then the host is ended —
    their result must be right; light ones (texts, `info`, `hasEditor`,
    check layout, move window, program name) 2 s, then a substitute (text =
    number, no editor, layout no) — the host may follow up later, until then
    further light calls give up at once, heavy ones wait at most until 10 s
    after the open request.
  - RT channel: live one block (at least 5 ms), render 30 s (then ended).
    Missed → silence in this block, counter `missedBlocks`; if the host is
    still on the old block, the next one stays silent without waiting. A dead
    host is noticed at once through `pidfd` (render: checked in 50 ms
    slices).
  - Watchdog (timer of the proxy, 50 ms): answer open for 10 s without
    anyone waiting by themselves, or real-time block 5 s in the host → end
    the host. Not for render blocks (the render waits for those itself).
  - A render in which a proxy did not get a block delivers no file but
    `plugin host failed during render (output incomplete): <names>`
    (`runRender`).
- **Crash and restart** (phase 3): dead = process ended (`pidfd`) or ended
  by unidaw (deadline, watchdog). The proxy notices it in the timer or
  before every op (`syncSandboxedPlugin` → `checkHost`), once per channel:
  keep the reason (signal, exit code, "not responding …"), count the crash
  per plugin (once per process), close the open window of the module in
  unidaw (`closeWindowOfLostHost`, without action, does not reopen). Then
  reload (message thread, synchronous): get or start the host of the group,
  `load`, bus layout, last state, `prepare` as last time; only after that
  it sets the new channel for the audio thread (`live`, atomic); old
  channels stay until the end of the proxy (the audio thread might still
  hold them). Values that unidaw set while the host was gone are sent
  afterwards. If the new host dies while loading, that counts as a crash.
- **Block list:** 2 crashes of a plugin in 60 s → blocked (`blocked`, stays
  silent, no reloading) until op `reloadPlugin {plugin}` (lifts the block
  for the plugin, reloads the module; other modules of the same plugin
  follow through their timer). If reloading fails without a crash (e.g.
  plugin missing), the module stays `failed` until `reloadPlugin`. New
  instances (open project, undo) also load when blocked — that is a step
  by the user, not a loop.
- **State:** through the control channel, byte by byte as in-process. The
  proxy remembers the last state (every `getState`/`setState`; undo reads it
  after every op) and delivers it when the host is gone — saving then does
  not delete it, the restart takes it.
- **Status:** `routing.plugins[].sandbox` {pid, missedBlocks, failed, group,
  state running|restarting|blocked|failed, crashes, restarts, message?}
  only for modules in the host process; `message` is the hint for user and
  agent (English). `position.sandboxSeq` counts at every failure, restart,
  block — the UI then loads the state (sign in the chain slot, hint with
  "Reload" in the parameter card, toast). `pluginWindow` on a module
  without a host: `plugin host not running: <name> (<hint>)`.
- **Plugin scan in a child process** (with and without sandbox): `scanPlugins`
  (`ops/Processing.cpp`) gives new/changed files per format to
  `scanPluginFilesInChild`; the child (`unidaw --plugin-scan <fd> <format>
  <files>`) writes one JSON line per file to fd 3 (not stdout — plugins
  write there themselves). If it dies by a signal, a fresh child scans the
  file in progress once more (`scanAgain`, also in the background) — the
  yabridge bridge of a Windows plugin sometimes aborts on a cold Wine start
  (its watchdog thread calls `std::terminate` when the Wine host exits
  early) and loads the second time. The deadline (120 s per try,
  `UNIDAW_SCAN_DEADLINE` in seconds for the tests) also gets the second try:
  in the same failure the Windows DLL sometimes waits longer than the
  deadline for a missing named pipe before it gives up. A
  second crash or deadline, or an exit without a signal count the file as
  broken, a new child continues with the next one. A file
  that takes longer than 10 s stays with its child in the background (rest of
  the 120 s), a new child continues with the next file at once — a hanging
  plugin does not hold back the list. A file without an answer for 2 s gets
  a new child for the other files behind it at once, in parallel (counted
  from the child's start-up line `{"i": -1}`; entries of the same LV2 bundle
  stay with the stalled child) — several hanging files cost about 10 s
  together, not 10 s each; the formats scan in parallel. `listPlugins` names it in
  `scanPending`, the next `scanPlugins` takes over the late result
  (`takeLateScanResults`). The scan child ends with unidaw
  (`PR_SET_PDEATHSIG`). Broken files are in the scan cache with the reason
  (until they change) and in `listPlugins` `scanErrors`. For `listPlugins`
  the scan child runs off the message thread (`prescanPlugins`, on the
  thread of the HTTP connection, `main.cpp`): the message thread only lists
  the files and takes the results into the cache, so other commands answer
  during the first scan of a fresh instance (10–13 s before). One prescan at
  a time — a second `listPlugins` waits and finds the cache full. The child
  starts on a thread that lives as long as unidaw: `PR_SET_PDEATHSIG` ends
  it with the thread that started it, and a slow file goes on after the
  answer. Without
  sandbox the same (before, it loaded the plugins in the process on the
  message thread: the Wine bridge, which sometimes waits 80 s on a cold
  start or aborts, held up the instance or took it along). Test:
  `plugin_scan_off_thread_flow`, `plugin_scan_no_sandbox_flow`.
- **Plugin scan after the start** (with and without sandbox): `main.cpp` starts
  `prescanPlugins` on a thread of its own right after the server listens,
  so the instrument and effect lists of the Flow UI and `listPlugins` of
  an agent come from the cache at the first opening (log `[plugins] scan
  after the start` and `… done in <s> s`). A `listPlugins` during it waits
  for it (the one prescan at a time) and scans nothing again; the Flow UI
  shows "scanning plugins …" meanwhile, as before. While a prescan runs,
  `scanPlugins` on the message thread (inside `search` or `batch`, an
  unknown plugin name in `addPlugin`/`pickInstrument`) takes only the
  cache and starts no second scan: `listPlugins` there carries
  `scanning: true`, the plugin group of `search` the error "still scanning
  plugins — more show up when the scan is done", an unknown name the hint
  "(the plugin scan is still running — try again when listPlugins
  answers)". Slow and broken files as above (`scanPending`, `scanErrors`,
  the 120 s deadline in the child) — the start never waits.
  `UNIDAW_PLUGIN_PRESCAN=0` turns it off; the suite does so for all its
  instances (each would scan every plugin of the machine, and the scan
  tests count the scan of their own `listPlugins`). Test:
  `plugin_scan_at_start_flow`.
- **Measurement** (phase 4, `docs/plugin-sandboxing.md`, section 0): render
  with real VST3/LV2 ~14 µs more per plugin and block, CPU +8 to +19 %, PSS
  ~21 MB per host; live not measured (manual task).
- **Missing after phase 4**: live measurement with real plugins; a hang in
  the render still costs 30 s once; every parameter text is a round trip
  (~0.4 ms); gestures and `changeProgramName` without an API test; a change
  of the grouping works only at the next load. An edit change starts new
  host instances (with `plugin` in the running host of the plugin), an open
  window opens again in the new host (as newly created in-process).

## Routing matrix

Plugins do not hang on tracks. Every plugin is a **module** in the project
(one exception: the live chain of a clip, section "Live chain per clip");
the tracks run freely through the modules over edges up to **Main**
(`source/Routing.{h,cpp}`, ops in `ops/Processing.cpp`):

- Nodes: group tracks `t<i>` (index as in `state.trackList`; lanes are not
  nodes, they run into their group), modules `p<N>`, group buses `g<N>`
  (submix, section "Groups (submix)"), `main`.
- Classes: `midiFx` (MIDI → MIDI), `instrument` (MIDI → audio), `audioFx`
  (audio → audio). MIDI goes only into midiFx/instruments, audio only into
  audioFx and Main; MIDI reaches Main only through an instrument. No loops,
  fan-in sums, fan-out is allowed. The error texts are API contract;
  `routing.matrix` returns the reason per cell — the UI does not duplicate
  the rules.
- No default instrument: a new MIDI track is silent until it is routed; a
  new audio track hangs on Main.
- Engine mapping (all in the edit, so per tree node; branches inherit): a
  module is a hidden bus track `[AuxReturn Bus N][Rack(Plugin)]`
  (`dawdRole=module`, solo-isolated) — the rack brings dry/wet for every
  plugin (`setWet`). Every edge is an AuxSend at the end of the chain of the
  source, its gain is the level of the edge (`setEdge`); Main is a bus like
  the modules (`dawdRole=main`, `[AuxReturn Bus 0]` → master). The track
  output of every track and every module goes into the void track (volume
  −∞, **not** muted — `isMuted (true)` inherits the mute of the target and
  would mute the sends of the source too). Send/return carry MIDI.
- **Feedback** (`Feedback.{h,cpp}`): the Tracktion graph is acyclic
  (`ReturnNode` silently drops fed-back sends). Feedback edges run through
  their own built-in pair: `dawdFeedbackSend` at the end of the source
  writes into a ring buffer (per edit + key), `dawdFeedbackReturn` in the
  target module before the rack reads it delayed (at least one audio block,
  up to 2 s), level, soft clip (tanh). The position counts in blocks — both
  run once per block, the minimum delay reads only finished written blocks
  (deterministic, also in the render). Audio only, target always a module
  (also itself). Feedback edges do not count for the loop check.
- **Sidechain** (`Sidechain.{h,cpp}`): `connect {sidechain: true}` puts the
  signal of a source (track or module, after its chain) as a key into the
  second input of an audio effect module (ducking). The engine knows
  sidechain only for plugins directly on a track (`Plugin::sidechainSourceID`:
  send after the source track, return with channel wires into the plugin
  input), plugins in the rack get none (`Plugin::canSidechain` is false in
  the rack). So its own built-in pair on the module track carries the key:
  `dawdSidechainIn` before the rack (source, wires 1/2 → 1/2 and key → 3/4),
  the RackInstance takes four channels and gives 3/4 to the rack pins that
  the wrapper rack has already connected to the sidechain pins of the plugin
  (built-in compressor: "Sidechain Trigger", VST3/LV2: second input bus);
  `dawdSidechainOut` after the rack empties 3/4 (otherwise the dry part
  would carry the key on). No engine patch, no delay. One key per module,
  without level (sidechain gain of the plugin); the compressor also switches
  on `useSidechainTrigger`. Sidechain edges count for the loop check (both
  directions), the Simple view marks them as complex; if the source goes
  away, `pruneSidechains` (after every changing op and at load) cleans up
  the key.
- **Simple mode**: one chain per track (`setChain`, order, rollback on
  errors), linked instances (`linkPlugin`: copy with the same settings, own
  signal; `setParameter` follows the link group `dawdLink`, wet stays per
  instance), sends as marked edges (`dawdSend` on the AuxSend).
  `routing.chains` derives the Simple view from the graph and marks what
  only Complex can show (feedback, branches, level ≠ 100 % in the chain).
  Edges after the last module are post-fader sends (`postSends`, decision
  `docs/decisions/2026-10-24-post-fader-sends.md`), not a branch: a marked
  send always, a normal edge into a module if the chain has an end next to
  it (Main, master chain, group — these edges are ends, never sends; without
  an end the only edge into a shared module is the end; a track without its
  own chain directly into the master chain ends there, `toMaster`, no
  send). The fader stays at the chain end, the AuxSend sits behind it
  (`[Rack][Fader][Meter][Sends]`). `setChain` takes them to the new chain
  end (kind and level stay). One graph, two views.
- Read view `routingState`: without `compact` with the cell matrix for the
  UI (per cell reason, feedback and sidechain reason); `compact` without it,
  `compact` + `reasons` the same reasons grouped per source (`allowed`,
  `blocked {reason: [targets]}`, each for edges, feedback, sidechain) — for
  agents (MCP `detail: true`; field test 1l: the matrix had 126,000
  characters).
- Track indexes of the API count only user tracks (`userTracks`), modules
  and void are invisible; new user tracks land before the routing tracks
  (automatic names "Track N" stay right). Lanes hang on at the back and take
  the next indexes — the stable address is the track name
  (`docs/decisions/2026-10-24-spurnamen-als-adresse.md`). `executeOp`
  turns a name in `track`/`insertTrack` into the index; a name that
  matches no track fails before the handler with `no such track: <name>`
  and changes nothing (before, the handler read it as index 0). In
  `connect`/`disconnect`/`setEdge` a track name in `from`/`to` becomes
  `t<index>` the same way (next to module and group names); a name that
  is a track and a module or group at once fails with `ambiguous name: X
  is track t<i> and p<N> - use the id`, an unknown name stays `no such
  node: X`.
- `ensureRouting` runs at every load: creates void and main track, cleans up
  half feedback edges and migrates old edits — v0 (plugins of the track →
  module chain up to Main, 4OSC of the MIDI track → instrument module, lane
  synths out), v1 (track output to master → main send, module plugin → rack
  wrap); edit field `dawdRouting=2`.
- `treeCompact` updates the track ids in `connect`/`disconnect` actions.

## Freeze/flatten

Since 2026-10-24 (`ops/Freeze.cpp`): play a track with its own chain as
audio — the plugins of the chain rest (CPU). Measured (render time, 32 s
song, 4OSC with 4 x 8 unison voices and four-note chords plus delay, Ryzen 7
4800H): live 2.4 s (7.5 % of the song length), frozen 0.7 s (2.1 %). So
such an instrument costs about 5 % real time; noticeable only with many
heavy tracks.

- **Own way instead of the engine's freeze point**: that one freezes
  plugins on the track itself; in unidaw the chain lies on module tracks
  behind AuxSends (the engine rejects that: "connected to other tracks
  through a Rack or aux send"), and it renders through `renderToFile`,
  which needs the progress bar when headless. unidaw renders with the
  existing render way (`renderWithParams`, clips of the track through
  `allowedClips` like the stems).
- **What is frozen**: the own chain in the Simple view (`ownChainOf` =
  `deriveChain`: modules that only their predecessor feeds, in order). The
  chain must be the only output of the track; before it no branch, no send,
  no feedback, no level ≠ 100 % — after the last module everything is free
  (sends, shared modules like a reverb, edge levels). Shared modules are
  never frozen; a track without its own module is rejected by `freezeTrack`
  with a reason, and so is an armed track (decision 2026-10-24; nothing
  changes).
- **Tap**: after the rack of the last module, before fader and sends — for
  the duration of the render an AuxSend from there to Main, the edges of the
  module and the fader of the track off (if it sits before the chain, it
  works frozen afterwards). 32-bit float WAV in `freeze/` next to the edit,
  rate of the device.
- **Frozen**: the audio lies on a hidden track (role `freeze`, not in
  `userTracks`) whose output is the group track — like a lane: mute and solo
  of the track apply too (the engine inherits both through the output
  target). The clips of the track and its lanes are silent, the racks of the
  chain are off (mark `dawdFrozenOff` = ItemID of the group, only this one
  turns on again with unfreeze). The audio runs through the chain — switched
  off racks let it through, buses, fader and sends stay live. This is stored
  in the edit (unfreeze/undo/treeOpen). `state` shows `frozen` per track,
  `renderStems` and `analyze {track}` take the frozen audio instead of the
  silent clips.
- **Lock**: `executeOp` rejects ops whose focus is a frozen track
  (`frozenGuard` through `focusOf`: notes, clips, lanes, arm, the modules of
  the chain) — "track N (name) is frozen; unfreeze it first". Free stay
  `trackMix`, automation of `t<i>.volume/pan`, `setEdge` from the last
  module on, favorites and everything on other tracks and shared modules.
  Section ops cut the frozen audio like clips (tails across a cut stay as
  they were rendered).
- **Flatten** (`flattenTrack`): final — the audio becomes a normal clip of
  the track (now audio), modules of the chain and the old material (also on
  the lanes) go, the track goes where the last module went (same levels,
  sends stay sends); the fader moves along. Automation of the edges of the
  last module is lost in the process.
- Both are node actions (process, focus the track) and undo steps.

## Clip FX

Since 2026-10-26 (`ops/ClipFx.cpp`):
`processClip {track, name, plugins, tail?}` runs an audio clip offline
through modules — effects on a clip, without a module in the chain of the
track (direct offline processing, per-item FX of the long list).

- **Chain = modules**: `plugins` are module ids or names, audio effects
  only, each once, in this order, with their settings now (dry/wet of the
  module applies). An agent creates an unwired module (`addPlugin {name}`
  without a track — silent in the mix), sets it up and removes it
  afterwards; a module in a chain works too. This way parameters, presets,
  plugin windows and sandbox apply as everywhere.
- **Render**: the existing way (`renderWithParams`, only this clip through
  `allowedClips` like clip render and freeze), 32-bit float, rate of the
  device (`freezeSampleRate`), range = clip + `tail` (0..30 s, tail). Taps
  as with freeze for the duration of the render: an AuxSend at the start of
  the group track (a lane runs into it there) into the bus of the first
  module, after the rack of each module a send into the next, after the last
  one to Main (bus 0, past the master chain); everything else on the track
  and after the racks (sends, fader, feedback) is off for that time. A muted
  clip or a muted lane sounds for the render. VST3/LV2 run in the sandbox as
  in the mix; if a block fails, the render returns the error and no file
  (`runRender`).
- **What is included**: the clip as it plays (offset, length, gain, pan,
  tempo/followTempo, warp, loop, reverse, transpose) — without its fades and
  the automatic crossfade: they stay on the clip and then work after the
  effects (otherwise doubled or before the reverb). After that the clip
  plays `media/<Clip>-fx.wav` 1:1: gain 0 dB, tempo 1, no
  followTempo/loop/warp, reverse off, offset 0, length + `tail`. So it no
  longer follows the song tempo (change tempo: `clear`, change, compute
  again).
- **Way back**: child `DAWDFX` on the clip — `ORIGINAL` (copy of the clip
  state before the first `processClip`, with `DAWDWARP`, `LOOPINFO`),
  `source` (its file), `file` (the computed one), per step `STEP {plugins,
  names, tail}`. Another `processClip` processes the computed file further
  (steps stack, `ORIGINAL` stays the first). `clear: true` resets the
  properties and children from `ORIGINAL` (name, mute and fades stay; first
  the file, at the end position and loop once more, because the engine
  converts loop points when setting reverse/followTempo) and reports the
  file to the engine (`validateFile`). Position: second x of the computed
  file = second x of the original from its start — a moved, shortened or
  split computed clip comes back at the same place with the same excerpt
  (only as long as it plays 1:1; otherwise the whole original at its
  start). `trimClip` before the start of the file is locked (the copy with
  silence before it would shift the way back).
- **Visible**: `state` carries `fx {steps, original, file}` per clip;
  `clipPeaks` shows the computed file. Node action process per step (also
  `clear`), undo, focus the track (locked on frozen tracks), locks during
  recording. Recipes: the module ids in the params make `saveRecipe` take
  the modules along on the node.
- **Engine finding**: computed files are stereo; a mono clip on the same
  track sounded +6 dB afterwards (CombiningNode: mono up-mix added its input
  to itself) — patch `tracktion-channel-remap-shared-buffer.patch`.
- **Live chain on the clip**: since 2026-12-05 a clip can also carry
  live plugins (next section); `processClip` refuses such a clip, the
  render would contain the chain and the clip would play it twice.

## Live chain per clip

Since 2026-12-05 (`source/ClipChain.{h,cpp}`, ops in `ops/ClipFx.cpp`;
decision `docs/decisions/2026-12-05-live-kette-je-clip.md`):
`addClipPlugin {track, name, plugin, format?, uid?, label?, index?}` puts an
audio effect live on one audio clip, `removeClipPlugin {plugin}` takes it
away. The one exception to "every plugin is a module".

- **Place**: the engine's plugin list of the clip
  (`AudioClipBase::getPluginList`). In the graph the chain runs right after
  the clip's audio, before its fades and before the chain of its track
  (`createNodeForAudioClip`); every render and freeze contains it. Only
  audio effects on audio clips (`isSynth`, `takesAudioInput`).
- **Why not modules**: a clip cannot be routed apart from its track. Sends
  from the clip into module buses fail in the engine: the clip node
  (`CombiningNode`) hides its inner nodes from the graph
  (`getDirectInputNodes` empty) and expects a chain without parallel
  inputs, so a return could not find the send. A module stays one plugin
  on its own bus track; a clip plugin is a plugin in the clip.
- **Address**: `c<N>` (property `dawdClipFx` on the plugin, unique in the
  edit) or a name (`dawdLabel`; one namespace with modules and groups —
  `checkModuleLabel` checks all three, ids like `c3` are not allowed as
  names). `pluginFor` (setParameter, listParameters) and the automation
  targets `c<N>.<parameter>` resolve it (`findClipPlugin`); the focus of an
  op on `c<N>` is the track of the clip (`nodeFocus`), so freeze guard,
  auto-branch and labels work as for modules.
- **Sandbox**: nothing of its own — the engine creates every plugin
  instance through the same formats, so VST3/LV2 at a clip run in the host
  process like modules. `state` shows `sandbox`/`hosting` per clip plugin.
- **Automation moves with the material**: curves are on the plugin
  parameters in song time (the engine plays clip plugins in edit time).
  `remapAutomation` (section ops) leaves them out; instead
  `syncClipChains` (after every mutating op in `executeOp` and in
  `ensureRouting`) compares the anchor `dawdFxAnchor` on the clip — song
  second of the source start, `getStartOfSource` — with the current one and
  shifts the curves by the difference. So moveClip, duplicateClip, section
  ops and the right half of a split (same source start) are right, trimming
  at the left shifts nothing. The same pass gives copies (split,
  duplicate) new ids; the copy loses the name.
- **Limits**: no wet knob, no sends, no plugin window, no recipes, no LFO
  (modifiers need a track); the chain sounds only while the clip plays, a
  reverb tail ends at the clip end (the clip node runs only over the clip
  length) — tails: a module in the track chain or `processClip` with
  `tail`.
- **Visible**: `state` clips carry `plugins [{id, name, label?, sandbox?,
  hosting?}]`; Flow UI: clip popover "Clip plugins" (list, add, remove),
  the clip shows the chain in its name. Node action process per op,
  undo, `treeOpen`. Test `clip_chain_flow`.

## Groups (submix)

Since 2026-10-24 (`ops/Groups.cpp`, graph part in `Routing.cpp`): several
tracks share fader, mute, solo and their own chain.

- **What the matrix could already do**: fan-in of several tracks into a
  module (bus compressor, shared reverb), level per edge, sends. What was
  missing: a bus without a plugin, a fader/mute/solo for it (a shared module
  has a fader, the API did not reach it; modules are solo-isolated, without
  mute), a name/folder in the timeline, stems per group — and `deriveChain`
  read an edge into a shared module as a branch (the fader would have moved
  before the chain).
- **Group = node of the matrix** `g<N>`, a bus like Main: hidden track
  `[AuxReturn Bus N][Fader][Meter][Sends]`, role `group`, solo-isolated,
  output into the void track, name in `dawdLabel` (address like a module
  name, unique across modules and groups). The bus number comes from the same
  sequence as the modules (`allocateBus`). A member is a track whose way to
  Main (normal edges, without sends) runs into the group (`groupPathOf`,
  `groupMembers`) — no second data store. Sends go past the group as in any
  console. Nesting works through an edge group → group (matrix).
- **No folder/submix of the engine**: it sums the track outputs of its
  children; in unidaw all outputs park in the void track and the signal runs
  through AuxSends — a folder would have nothing to sum, and the members
  would have to move in the ValueTree (track indexes, lanes through the
  output target). The mute of the engine still works: mute of the group bus
  silences its sends (`TrackMuteState` of the AuxSends).
- **Chain and fader**: for `deriveChain` a group is an end like Main
  (`toGroup`), not a branch — fader after the chain, freeze and `setChain`
  of the members stay as they were; `addPlugin at: end` of a track lands
  before the group. The own chain of the group: `addPlugin {after: g3}`,
  `setChain {group}`; its fader sits after the chain as with tracks
  (`groupFaderOf`, `syncFaders` moves it along, mark `dawdFaderOf` = `g3`).
- **Ops**: `createGroup {name?, tracks?}` (bus into the input of Main or the
  master chain, end edges of the tracks into the group, levels stay),
  `setGroup {track, group|""}` (in, move, out into the Main input),
  `removeGroup {group}` (members go where the group went, level = in × out ×
  group fader, at most 100 %; `warning` names curves and modifiers on
  `g<N>.volume/pan` that are lost with the bus), `groupMix {group, volumeDb,
  pan, mute, solo, name}`. A module on the way that also feeds another track
  (shared instrument) moves along — both must go into the group together,
  otherwise an error before any change. All are node actions (process,
  `groupMix` merged per group), undo steps; focus `song`, `setGroup` the
  track (free also on a frozen track — the edge lies after the chain).
- **Mute/solo** are listening aids as with `trackMix` (decision 2026-10-20):
  mute through `listenMute` on the group bus, solo switches all members to
  solo (also those of nested groups; `solo` of the group = all members
  solo). Renders, `peak` and `analyze` ignore both.
- **Reading**: `state.groups` (id, name, members, volumeDb, pan, mute, solo,
  chain, targets, fader — the fields for timeline and mixer),
  `trackList[i].group` (innermost group), `routing.groups`, rows/columns of
  the matrix, `chains[].toGroup` and chains of the groups (`group`),
  `levels.groups` (level at the fader of the group).
- **Stems**: `renderStems {groups: true}` — one stem per outermost group
  (its tracks with lanes and freeze audio, through the group), the other
  tracks individually.
- **Freeze/sections**: freeze of a member freezes its chain, the edge into
  the group lies after it (stays live); a group itself has no material and
  is not frozen. Section ops cut and move the automation of the group fader
  like any curve.
- **Automation**: `g<N>.volume` / `g<N>.pan` (decision G2), the fader after
  the chain of the group — the curve (and a modifier) moves with it (section
  "Automation"). Flow UI: "A" in the header opens the lane under the group.
- Flow UI: group as a folder in the timeline (header with fader, S/M, chain,
  "+" for a plugin in Process, × dissolves; members indented, collapsible),
  drag a track header onto the header = into it, onto "+ Group" = new group,
  onto the "+" row = out; Simple view shows the chain of the group, Complex
  the group as row and column; export "groups as one".

## Comping

Since 2026-10-24 (`compLane`, `ops/Comp.cpp`, helpers `compRange`/
`compRanges` in `EngineHelpers`): a different lane plays per time range.

- **The comp is a lane** of the group ("<track>.comp", mark `dawdComp` on
  the track) made of copies of the take clips; each part remembers its
  source lane (`dawdCompFrom` = ItemID). The first `compLane` creates it as
  a copy of the lane that is playing now; every further one replaces the
  range. It becomes the active lane — `laneActive` stays the whole-song case
  (one whole take, or the comp back). New takes do not count it in their
  number.
- **Why clips and not own data or mute automation**: section ops (time
  helpers cut and move clips), undo (snapshot of the edit), freeze (renders
  the playing lanes), render and `exportMidi` (muted lanes are missing) work
  without a line of comp code; the takes stay untouched. Mute automation
  would work only for audio (the fader of a MIDI lane scales attacks at
  most, held notes would keep sounding), own range data would have to be
  followed by all time helpers.
- **Fade** (`fadeMs`, default 10 ms): centered on the border — the old part
  runs half a fade into it, the new one begins half a fade before. The
  overlap is a crossfade like any other: crossfade on by default, also for
  clips of older projects at load, curve convex as long as none is set
  (`refreshAutoCrossfades`, marker `dawdAutoCurve`; decision
  `docs/decisions/2026-10-25-crossfade-standard.md`). MIDI cuts hard: a note
  belongs to the part in which it begins.
- `state`: the comp lane carries `comp` [{lane, name, start, end}] (middle of
  the fade as border, the same lane in one piece as one range), its clips
  `compFrom`. Node action process (focus the group; in the collect node
  arranging like `splitClip`), undo step; locked on a frozen track.
- UI: every take of a group with at least two takes has a bar at the bottom
  — colored where it plays in the comp; dragging in it = `compLane`. The
  comp parts carry the color of their take on top.

## Undo/redo

`undo`/`redo {steps?}` (`source/Undo.{h,cpp}`, ops in `ops/Tree.cpp`) work
through snapshots, not through the UndoManager of the engine — it knows
neither the node actions in `tree.json` nor auto nodes. Before and after
every undoable op (`isUndoableOp`: all with a node action except `record`,
plus the fine tuning `setParameter`, `setEdge`, `setWet`, `trackMix`,
`groupMix`, `laneActive`, `pluginWindow` when closing after a change in the
editor) `executeOp` remembers the edit of the node (ValueTree after
`flushState`) and its actions. Undo writes the before state into the node
file and loads it; if the op created a node through auto-branch (or
`bounceNode` its bounce node — redo restores it with the bounce as base),
it disappears (not if someone has branched from it by hand in the
meantime). If it carried a note, the reply says so (`removedNotes`,
`warning`); tree ops on it append the reason to "no such node". Redo
restores the after state, with the node (same id, base = state of the
parent node; note and label as with undo). Only the actions of the affected
node are rolled back — labels, favorites, terminate on the tree stay.
History: 50 steps per project, in memory; a new op discards redo;
`treeOpen`, `treeSeed`, `treeReset`, `treeDelete`,
`treeCompact`, `newEdit` and `openTestProject` clear it (`clearsUndo`),
`treeClose` clears it itself. With several open projects each one keeps
its own history (section "Several open projects"). `batch` creates one
step per command. `undoDelete` stays for the toast after deleting and
removes an auto node that became empty in the process (node field `auto`).
Fader gestures over OSC (command with `osc` address,
`UndoStep::mergeKey`): if a step with the same address follows on the same
node in less than 1 s, `pushUndo` only moves the after state of the last
step — a gesture is one step (section "OSC remote control").

## Sections as time ranges

Since 2026-10-24 (decision
`docs/decisions/2026-10-24-sections-als-zeitbereiche.md`): sections are
time ranges without gaps (ripple stays), the material is free — clips,
recordings and automation may run across section borders. The helpers in
`EngineHelpers` (`splitClipAt`, `insertTime`, `removeTime`, `duplicateTime`,
`reorderTime`, `autoSection`) carry all section ops; no op cuts by itself.
They also cut the frozen audio (`clipTracks`: user and freeze tracks,
section "Freeze/flatten").

- **No cutting at the section end**: `addClip`, `addMidiClip`, recording,
  `moveClip`, `trimClip`, `duplicateClip`, `setMidiNotes` (grows up to the
  next clip of the lane), `stretchClip`, `warpClip` and `loopClip`.
- **Auto-section**: if material reaches past the last section,
  `autoSection` appends a new one — up to the end of the material in whole
  bars (rounded up), name "Section N", tempo/time signature inherited; the
  reply carries `autoSection`. For recording at stop. On the node it is its
  own collect action `addSection {name, auto: true}` after the action of the
  triggering op (`recordAutoSection`, decision 2026-10-24), in the same node
  — no auto-branch in the middle of an op; kind of the node and take data
  stay, undo takes both back. Way back (`retractAutoSection`, 2026-10-29):
  if the material withdraws in the same node (`trimClip`, `deleteClip`,
  `moveClip`, `stretchClip`, `warpClip`, `loopClip` — chops from a whole
  stem), the last section shrinks if it is an auto-section of this node
  (mark `dawdAutoSection`) to the end of the material in whole bars or falls
  away with its action (`autoSectionShrunk`/`autoSectionRemoved`);
  `updateSection` removes the mark — once touched it stays.
- **Insert time** (`addSection` in the middle of the song, lengthen a
  section, copy in `duplicateSection`): a clip over the insert point is
  split (decision 2026-10-24), the back part moves along; the automation
  holds the value of the point in the gap.
- **Remove time** (`deleteSection`, shorten a section, `treeCompact`): clips
  in it fall away, clips over the borders are cut there; automation in it
  falls away, at the seam it jumps.
- **`moveSection`**: clips are split at every border where the shift
  changes; each part moves with its section, the automation piece by piece
  too.
- **`duplicateSection`**: copies the clip parts (also of clips that begin
  before), the automation and the markers of the range.
- Splitting/cutting keeps the material at its song time: MIDI notes that a
  part would only hide fall away (as with `splitClip`), the audio offset
  only grows (`setStart` with preserveSync, never below 0 — see
  `trimClip`). A cut-off part has a free name ("long6 2") and is no longer a
  pattern copy.
- Automation is moved piece by piece: at every piece border a point holds
  the value of the old curve; points that change nothing fall away again — a
  curve outside the range keeps exactly its points.
- **Markers** (2026-10-25): named points in time next to the sections, in
  the edit under `DAWDMARKERS` (so per node, undo through the snapshots).
  The time helpers take them along like clips: insert shifts, remove deletes
  those in the range, reorder moves them with their piece (switch
  `markersFollowTime` in `EngineHelpers.cpp`; recommendation, 2026-10-25),
  `duplicateTime` copies them with a unique suffix ("Drop 2", 2026-10-25).

## Video in the timeline

Scoring to picture (decision
[2026-12-05-video-im-browser](docs/decisions/2026-12-05-video-im-browser.md)):
unidaw has no video decoder, the browser plays the picture.

- **Storage**: `setVideo` (`ops/Video.cpp`) writes `DAWDVIDEO` into the
  edit (`file`, `offset` = song time of frame 0, may be negative; from
  `ffprobe`: `fps`, `duration`, `width`, `height`, `hasAudio`). Like the
  markers it is per node, undo goes through the snapshots, `bounceNode`
  takes it into the new node and shifts the offset by the start of the
  bounced range (`videoCopy`/`putVideo`). The file is referenced, not
  copied; `state.video` adds `missing` when it is gone.
- **Serving**: `GET /video?path=<file>` (`main.cpp`) answers byte ranges
  (206 with `Content-Range`, at most 8 MB per answer, 416 behind the end)
  — the browser seeks with them. `HttpServer::handle` gets the raw headers
  for that, `HttpReply::headers` carries extra header lines.
- **Flow UI**: panel "Video" at the top of the right column (`#videoEl`,
  muted), bar in the ruler from the first to the last frame (`#videoBar`,
  drag = `setVideo {offset}`). `syncVideo(t)` runs in `drawPlayhead` with
  the playhead time of the UI: stopped it seeks to the middle of the
  frame under the playhead (a time on a frame border would show the one
  before), playing it plays and corrects drift by the rate (0.9–1.1),
  above 0.25 s it seeks. Outside the video the picture is hidden.
- **ffmpeg** (optional, from the PATH, never bundled): `addVideoAudio`
  takes the sound into `media/<video>-audio[-from-<ms>ms].wav` once and
  inserts it like `addClip` on a new track; `setVideo {testPattern}`
  builds `media/sync-test-<fps>fps-<s>s.webm` (frame number as 12 bit
  blocks on top, white = 1, highest bit left; flash and 1 kHz beep of
  40 ms on every full second). `video_flow` reads the frame number from
  the picture in headless Chromium (`tests/video_sync_check.js`).

## Spectrum 3D of a clip, a track or a song

A read-only view to explore material: time × frequency × level as a
landscape that turns with the mouse.

- **Data**: `clipSpectrum {frames?, bands?}` (`ops/Processing.cpp`, next to
  `clipPeaks`) with one of three sources (`source` in the answer):
  `{track, name}` = an audio clip — reads its file like `clipPeaks` (clip
  time → file seconds via `clipSourceTime`: tempo, loop, warp markers),
  before gain, fades and clip plugins, MIDI clips are refused;
  `{track}` without `name` = the whole track rendered like a stem
  (`renderMixRange`: lanes, MIDI through its instrument, its chain, no
  master chain; `section` or `start`/`end` narrow it, `start`/`end` in the
  answer in song seconds); `{file, start?, end?}` = an audio file (the
  reference song, `start`/`end` in its seconds). One FFT of 4096 samples
  (Hann, mono sum) per frame centred on it, bands on a log axis from 30 Hz
  to 16 kHz (at most 0.45 × sample rate); per band the loudest bin, bands
  narrower than a bin interpolate between the two bins around their
  centre. `db[frame][band]` in whole dBFS (−120..0, sine at full scale =
  0), `peakDb`. No guard beyond an edit, no version, no node action.
- **Flow UI**: component `spectrum3d` (`#spec3dStrip`), not in the default
  arrangement — "3D spectrum" in the popover of an audio clip
  (`#clipSpec3d`), 3D in the Reference panel (`#refSpec3dBtn`, source and
  range of the panel, `refParams()`) or the source menu of the panel
  (`#spec3dSrc`: the clip last opened, every track — lanes go with their
  track —, Reference) put it into the dock area (`openSpectrum3d`) and load
  128 frames. The time labels show the seconds of the song or the file
  (`start` of the answer). Own WebGL, no library: one triangle mesh with
  depth buffer (colour and light per vertex in JS, floor 72 dB under the
  peak), a box frame, axis labels on a 2D canvas above projected with the
  same matrix. The picture is scaled so the box fills the canvas at zoom 1
  whatever its aspect. Drawn only on a change (data, drag, wheel/pinch,
  resize) — no animation loop; `spec3d.frameMs` keeps the last draw time.
- **Test**: `spectrum3d_flow` (fundamentals of a rising saw line, the MIDI
  track Bass rendered through 4OSC with its four notes, a file with range,
  error texts, guide via the API; `tests/spectrum3d_check.js` in headless
  Chromium with SwiftShader at 1366 × 768: opens, draws, turns, zooms, 60
  redraws, the source menu switches to the track). Test project and guide
  `spectrum-3d`.

## Audio editor

One audio clip large, edited at the waveform — the counterpart of the piano
roll for MIDI clips. No own ops: everything runs on the ops the timeline and
the clip popover use, the backend checks the rules.

- **Flow UI**: component `audioed` (`#audioEdStrip`), not in the default
  arrangement. A double click on an audio clip in the timeline
  (`openAudioEditor`) puts it into the area of Notes (otherwise the
  largest) and remembers the clip by track and clip name (`aeEdit`); a
  deleted or renamed clip leaves the hint. Until then a double click there
  set a warp marker — that moved into the editor. `drawAudioEditor` builds
  the same `.clip` element as the timeline (class `aeclip`, no
  `data-name`) at its own scale: `clip._pps` = the clip plus 6 % margin on
  both sides over the width; `clipPps(clip)` gives `warpGrip`, `loopBar`,
  `addWarpMarker` and `dragLabel` the scale of either place. Handles: the
  edges trim (`trimClip`, 1/16 grid, Shift = free), squares at the top
  corners set the fades (`setClip fadeIn/fadeOut`, 1/100 s), the line the
  gain (`setClip gainDb`, top +24 dB, bottom −48 dB, 0.5 dB steps), a
  double click in the waveform a warp marker (`warpClip`); buttons Reverse
  and Normalize (`setClip reverse`, `normalize: peak, targetDb −1`), Loop
  (`loopClip count 2` / `on: false`), Warp to beats (`warpClip detect` /
  `clear`). The waveform comes from `clipPeaks` with one bucket per 2 px
  and shows gain and fades (linear envelope). One gesture = one op = one
  undo step; no redraw of the editor during a drag.
- **Test**: `audio_editor_flow` (test project and guide `audio-editor`
  walked via the API with names; `tests/audio_editor_check.js` in headless
  Chromium at 1366 × 768 and 390 × 844: the double click opens it without
  an op, each drag and button sends exactly its op, the daemon has the
  result).

## Harmony view

What happens musically in the song or the reference, in one panel
(2026-12-08): chromagram over time, key with its scale, chords and
sections.

- **Data**: `analyzeHarmony {file? | section?/start?/end?/track?, bpm?,
  firstDownbeat?, beatsPerBar?, columns?}` (`ops/Analysis.cpp`, next to
  `analyzeStructure`) — one pass of `computeFeatures`, `detectTempo` (or
  the given grid), `detectKey` and `analyzeStructure`
  (`source/MusicAnalysis.*`), shaped for drawing: `chroma[column][pc]`
  (C = 0; `columns` 16..1024, default 256, over `length` of the source;
  the energy-weighted mean of the chroma frames per column, the loudest
  pitch class = 1, scaled by the square root of the column energy against
  the loudest column, silence under 2 % = 0), `key`, `tonic`, `mode`,
  `scalePcs`, `pitchNames` (sharps or flats after the key), `chords
  [{start, end, chord}]` (neighbours with the same name merged),
  `sections [{label, role, start, end, startBar?, bars?, energy}]`,
  `downbeats`, `bpm`, `timeSig`. Times in seconds of the source (file
  seconds or song seconds). Read-only, no version, no node action.
  Alternatives, hints and `sectionCommands` stay with `detectKey` and
  `analyzeStructure`.
- **Flow UI**: component `harmony` (`#harmonyStrip`), not in the default
  arrangement — View menu "+ Harmony" or "Harmony" in the Reference panel
  (`#refHarmBtn`, source Reference). Source `#harmSrc`: Song (the whole
  mix) or Reference (file, source and range of the Reference panel,
  `refParams()`); Analyze (`#harmRun`) asks for 384 columns. One 2D
  canvas (`harmonyDraw`): sections on top (colour per letter), chord names
  below, then 12 chroma rows (C at the bottom, notes of the key tinted, the
  label column bright for the scale and white for the tonic), bar lines
  from `downbeats`, a seconds axis. The tooltip names time, chord and
  section; a click into the view of the song sets the play cursor
  (`cursorPos`). A new project clears the view.
- **Test**: `harmony_view_flow` (key, sections A B A B at the bar borders,
  chroma of the C and F bars, the rendered song as a file, range, error
  texts, guide via the API; `tests/harmony_check.js` in headless Chromium:
  View menu → + Harmony, Analyze draws, click sets the play cursor). Test
  project and guide `harmony-view`.

## Comments on the UI

A user marks a panel of the Flow UI (or a spot in it) and writes a
comment — "a zoom is missing here" (2026-12-09). For every user, not only
for development.

- **Address**: the component id of the layout model (`COMPONENTS` in
  `flow.html`, `docs/ui-konzept-v0-3.md`) and optional the spot as `x`/`y`,
  fractions (0…1) of the component's root — never a DOM path, so a mark
  stays right when the layout moves the panel or the window has another
  size. Without `x`/`y` the comment is about the whole panel. Routing and
  Mixer share their root: the open one counts.
- **Data**: ops `listUiComments`, `setUiComment {component, x?, y?, text}`
  (new) or `{id, text?, component?, x?, y?}` (change; `x`/`y` null = whole
  panel), `deleteUiComment {id}` (`ops/UiComments.cpp`, family session,
  guard `no tree`). Stored in the project: `<project>/ui-comments.json`,
  format `unidaw-ui-comments`, version 1, `next` (ids are never reused),
  `comments [{id, component, x?, y?, text, created, updated?}]`; replies
  add `number` (1, 2, 3 … in the order of the ids — what the marks show).
  Text trimmed, at most 2000 characters. Like views these are notes about
  the workplace, not the song: no version, no node action, no song undo.
  The UI offers Undo in the status line after a delete (a new comment with
  the old place and text).
- **Flow UI**: Comment (`#commentBtn`, speech bubble in the Help group of
  the top bar; on the phone in ⋯) or the search command "Comment on the
  UI" turns comment mode on: the list `#commentPanel` opens at the top
  right, the panels show a cross pointer, and a click on a panel asks for
  the comment (`#cmtAsk`, Enter saves) instead of using the panel — the
  pointer and click events stop at the document (capture), so nothing in
  the panel moves. The top bar, area heads, handles, the status line, the
  guide box and the list itself work as usual. Each commented panel gets
  a dashed frame, each comment a numbered mark at its spot (layer
  `#cmtMarks`, placed from the root's rectangle every 300 ms while the
  mode is on). The list: number, panel ("· hidden" when the view does not
  show it), text, Edit (inline, Enter saves) and Delete; a click on an
  entry or a mark shows the panel if needed and lets frame and mark flash.
  Esc closes the box, the edit, then the mode. Marks only show in comment
  mode. The list is loaded when a project opens.
- **Test**: `ui_comments_flow` (error texts without change, spot rounded,
  edit keeps the spot, ids not reused, file format, no version and no undo
  step, after treeOpen; guide via the API; `tests/ui_comments_check.js` in
  headless Chromium: a click on the clip asks for a comment and selects
  nothing, mark on the spot, second in Routing, Edit/Delete/Undo, same spot
  after a reload, a hidden panel shown from the list, Esc gives the
  timeline back, phone size). Test project and guide `ui-comments`.

### Todos from comments on the UI

The comments go to the agent of the chat (section agent chat), which turns
them into todo files (2026-12-09). For every user.

- **Send**: `sendUiComments {ids?, view?, titles?}` (`ops/UiComments.cpp`,
  family session, guard `no tree`) sends the comments — default all not
  sent yet; `ids` sends these (again) — as one message to the running
  agent (like `agentSend`, context "Comments on the UI: n comments"): an
  instruction, then one comment per line as JSON `{id, component, title?,
  view?, x?, y?, text}`. `titles` maps component ids to the panel titles
  and `view` names the view of the UI; the Flow UI passes both. It marks
  the comments `sent` (time) and `sentTurn` (step of the chat). Errors
  without change: no agent running, no comments, all sent, unknown id,
  agent busy. Screenshots of the spot are not sent.
- **Write**: the agent calls `writeUiTodo {title, description, done,
  component?, comments?}` once per issue (several comments on the same
  issue = one todo). It writes `<folder>/<YYYY-MM-DD>-<slug>.md` (slug from
  the title: a-z, 0-9, `-`, at most 60 characters; `-2`, `-3` … when the
  name exists) and adds the file name to `todos` of the comments it
  covers. Title one line (120 characters), description and done required.
- **Folder**: `uiTodoSettings {folder?}` — absolute, `~/…` or relative to
  the project; `""` = default `todos` in the project. Stored in
  `<config>/ui-todos.json`, applies to this unidaw, not to the song. Reply:
  `folder`, `default`, `path` (without an open song only `note` for a
  relative folder).
- **Format of a todo file** (for other agents and tools):

  ```markdown
  ---
  title: "Timeline: a zoom to the selected clip is missing"
  status: open
  created: 2026-12-09
  component: timeline        # panel id of COMPONENTS, optional
  comments: [1, 2]           # ids in ui-comments.json, optional
  source: unidaw-ui-comments
  ---
  ## Description
  What the user noticed and what to change.

  ## Done when
  One checkable sentence.
  ```

  unidaw only writes these files; it does not read or change them later.
- None of the three ops changes the song: no version, no node action, no
  undo (the files belong to the user).
- **Flow UI**: "Send to agent" (`#cmtSendBtn`) in the head of the comment
  list starts the agent if it does not run, sends the comments not sent
  yet and opens the Agent tab. The chat shows the message, every
  `writeUiTodo` call and after it a line "Todo written: <file>" (title:
  the full path); when the step ends the list reloads and shows "sent ·
  todo: <files>" under each comment. Settings → Agent: field "Todo folder"
  (`#todoFolder`) and the folder it writes to.
- **Test**: `ui_comment_todos_flow` (own instance with the stub agent CLI:
  message and context, two todos from three comments, file format, the
  comments name their files, `-2` for the same title, folder absolute /
  `~/` / default, error texts, no version; guide via the API;
  `tests/ui_comment_todos_check.js` in headless Chromium: Send to agent,
  chat lines, list, Settings, phone size). Test project and guide
  `ui-comment-todos`.

## Global search

One search field over everything, with a command palette in the Flow UI
(2026-12-08).

- **Data**: `search {query, scope?, limit?, plugin?, filter?}`
  (`ops/Search.cpp`, family session, no guard, read-only, no node action)
  — kinds `op`, `track`, `clip`, `node`, `plugin`, `preset`, `sample`,
  `recipe`, `view`; `scope` is one kind or a list (a component searches
  only its own), `limit` is per kind (default 8, at most 50). It only
  merges the ops that already search each kind, so a hit is what that op
  finds: the op table (`opTable`), `state {only: trackList}` (lanes give no
  track hit; their clips carry the track they belong to in `track`, the
  lane in `lane` and its index in `index`), `treeState {compact}` (nodes by
  label, note and `#<id>`; hit with `node`, `status`, `favorite`,
  `current`), `listPlugins {query}`, `findPresets {plugin, query}` per
  module of `routing` (hit with `load`: the exact `loadPreset`
  parameters), `findSamples {query}`, `findRecipes {query}` (sample and
  recipe hits carry every field of their op; the recipe's kind as
  `recipeKind`), `listViews`. `plugin` (id or name of a module) narrows
  presets to that module; `filter` (an object, only with exactly one scope
  of plugin, preset, sample, recipe) goes along to the op of that kind —
  the narrowing of a component, e.g. `{class: "instrument"}` or `{kind,
  status, tags, plugin}` of the recipe catalogue. Tracks, clips, nodes and
  presets need an open song and are missing without one. Every word
  must be in the text; a text that starts with the query comes first, then
  word starts. Reply: `groups [{kind, total, hits, error?}]` in the order
  of the kinds.
- **Flow UI**: `#searchBtn` in the top bar ("Search Ctrl K" from
  1500 px; below only the icon, and below 1400 px the brand only its logo,
  so the bar keeps room to drop a tab on; when the bar is full, as on the
  phone, it is the last control the ⋯ menu takes — entry "Search") or Ctrl/Cmd+K anywhere
  opens `#paletteDlg`: field `#paletteInput`, scope chips
  `#paletteScopes`, hits in groups `#paletteList` (↑ ↓, Enter, click). The
  page's own commands (`paletteCommands`: transport, undo/redo, export,
  dialogs, "Show <component>" from `COMPONENTS`) are matched in the page
  at once, the rest comes from `search` 150 ms after typing. Enter runs
  the hit through its op: track and clip are selected like a click (the
  clip sets the play cursor and scrolls into view), a plugin goes to the
  end of the selected track's chain (`addPlugin {track}`; without one it
  is added unwired), a preset loads (`loadPreset` with `load`), a sample
  goes onto the selected audio track at the cursor as a new lane
  (`addClip`, like a drop; Shift+Enter or ▶ only listens), a recipe is
  applied (`applyRecipeUi`), a view shown (`switchView`), an op asks for
  its parameters as JSON in the same field and runs (Esc goes back to the
  hits), a node is continued (`treeCheckout`, like a click on it).
  `openPalette(scope)` opens it narrowed to one kind.
- **Search in components** (2026-12-08): the components have no search of
  their own. Pickers open the palette in their scope with
  `openPalette(scope, {title, params, run})` — the head says "Search ·
  <title>", `params` (`plugin`, `filter`) go along with `search`, and
  Enter does what the component does (`run`); another chip, e.g. All,
  leaves the component and searches globally. The song tree (magnifier
  `#treeSearchBtn` → scope node), the instrument list of a MIDI track
  (`#instrSearchBtn`, filter class instrument → `createTrack` or
  `pickInstrument`), every plugin list (entry "⌕ Search plugins…" of
  `pluginPicker`, e.g. `#addPluginSel`) and the effect list of a clip
  ("⌕ Search effects…", filter class audioFx → `addClipPlugin`). The
  components with a list of their own call `search` with their scope and
  show its hits: presets of a module (scope preset, `plugin` = the
  module; without words the whole list of `findPresets`), the sampler
  library (scope sample) and the recipe catalogue (scope recipe, its
  filters as `filter`; without words `findRecipes` lists the catalogue);
  a magnifier next to the field (`searchBtn`, `#recipeSearchBtn`) opens
  the palette with the same words, narrowed to the component's kind
  (presets of that module); the chip All searches everywhere. Search by sound (≈, CLAP text or a
  similar file) is no word search and stays with `findPresets {text}` and
  `findSamples {text|like}`.
- **Asking the agent** (2026-12-08): with words there is always the hit
  "Ask the agent" (group Agent) — first when nothing else is found, else
  last; Ctrl+Enter asks at once. It goes to the agent of the Agent tab
  (section Agent chat): `agentStart` if it does not run, then
  `agentSend {text, context}` — context: "Asked in the search of the Flow
  UI", the component (`title` of `openPalette` opts), the scope chip, the selected track. The hits make
  room for the answer (`#paletteAgent`: own message, tool lines, text,
  "N changes", polled with `agentStatus {since}` from the reply until the
  `done`/`exit` of its turn); the changed places light up like in the chat,
  "Undo this step" (`agentUndo {turn}`), "Open in chat" shows the Agent tab
  with the same step (it shows the context under the message). Enter asks
  more, Esc goes back to the hits.
- **Test**: `global_search_flow` (each kind, lanes, limit, error texts,
  read-only, without a song, guide via the API;
  `tests/global_search_check.js` in headless Chromium: Ctrl+K and Enter
  for every kind, Esc in the parameter step, scope chip, phone size).
  Test project and guide `global-search`. `component_search_flow` (nodes,
  plugin/filter, error texts, each component kind against its op, guide
  via the API; `tests/component_search_check.js`: each component shows
  the hits of the global search with its scope, Enter does the
  component's action, chip All, magnifier, phone). Test project and guide
  `component-search`.
  `search_agent_flow` (stub CLI:
  context before the text, apart in the event, guide step only with
  context, busy; `tests/search_agent_check.js`: agent first without hits,
  last with hits, answer and change in the palette, marks, Undo this step,
  Open in chat, context of a component); test project and guide
  `search-agent`.

## Tempo and time signature per section

Sections optionally carry tempo and time signature (`dawdBpm`, `dawdTimeSig`
on the marker, `EngineHelpers` — `sectionTempos`, `applySectionTempos`).
Without its own value the predecessor applies, the first section without a
value gets 120 BPM 4/4. The tempo track of the engine is rebuilt from the
sections after every section op and at load (change as a jump at the section
start, time signature rounded to the next beat). **Tempo ramp** (2026-10-25,
`dawdRamp`, `updateSection {ramp}`; preset): the point at the start of a
section with ramp has curve 0 (linear in beats up to the next point) instead
of 1 (jump); its tempo glides to the tempo of the next section. The section
keeps its seconds; the beat of the next point depends on the ramp —
`applySectionTempos` adjusts it until the engine hits the second of the
section start. The tempo track counts bars of a section with ramp
(`sectionBars`), setting `bars` recomputes the steps of the engine
(`secondsForBars`: 4 steps per beat, 1..100, each with the tempo at the
start of the step); beats of the engine count in denominator values (in 3/8
eighths: 240 / (bpm · denominator) s, bpm counts quarters), so a bar has
`num` beats (test tempo_ramp_eighths_flow); `exportMidi` writes the same
steps. **Always without remap**: `TempoSetting::setBpm` converts all
positions in the edit to the beat position — unidaw keeps sections and clips
in seconds (`set (…, false)`). MIDI notes lie in beats and follow the tempo.
Notes get into the clip through `mergeNotesRelative` (the engine reads
timestamps as absolute edit time). Audio clips with followTempo (also warped)
keep start and length in seconds, their material lies in beats; but the
engine keeps the offset (trimmed, warped, position in the loop) in seconds.
So all section ops and `treeCompact` remember the offset in beats before the
change (`followTempoOffsets`) and restore it after `applySectionTempos`
(`keepOffsetBeats`, EngineHelpers) — also with ramp and inherited tempo
(2026-10-26).

**MPE: expression per note** (2026-12-05; decision
`docs/decisions/2026-12-05-mpe-expression-per-note.md`): bend, pressure and
slide of a note lie as `PITCHBEND`/`PRESSURE`/`TIMBRE` children of its
`NOTE` in the `MidiList` (beats from the note start, bend in semitones),
the value at beat 0 also as the note's `bend`/`pres`/`timb` property, which
the engine sends before the note-on. The API writes them as note fields
`bend`/`pressure`/`slide` (`parseNotes` → `attachNoteExpression`, editNotes
via `setNoteExpression`, all in `EngineHelpers`) and `clipNotes` reads them
(`noteExpressionVar`). `updateMpeMode` keeps the engine's `mpeMode` of the
clip equal to "a note has expression": then playback spreads the notes over
the member channels 2–16 of the lower MPE zone with a bend range of 48
semitones. 4OSC reads it with its `mpe` property (setting `MPE` in
`PluginSettings`); `mpeWarning` (ops/Media.cpp) warns when the instrument of
the track is a 4OSC without it. Piano roll: orange bend line per note,
Shift+drag on a note = bend ramp via `editNotes`; saving the roll sends the
expression along with `setMidiNotes`. Test: `mpe_flow`, test project and
guide `mpe-bend`.

**MIDI controllers and export** (2026-10-24): controller events (CC,
pitch bend) lie in the `MidiList` of the clip in beats from the start of the
content, values in 14 bit (CC `<< 7`, pitch bend 0..16383). The API speaks
beats from the clip start and MIDI values (CC 0..127, `pitchBend`
−8192..8191): `setControllers` replaces the curve of a controller,
`clipNotes` reads it (`clipControllers` in `EngineHelpers`), `copies: true`
changes all clips of the pattern as with `setMidiNotes`. Splitting and
cutting leave the events at their song time like the notes. When a clip
starts (and at every jump) the engine sends the last value of each
controller before the position; if there is no pitch bend there, it sends
the middle (patch `tracktion-midi-pitchbend-reset.patch`, decision
2026-10-24) — otherwise the instrument would hold the bend of an earlier
clip or of a deleted curve. `exportMidi` writes the same into the file (per
clip at the start of the exported range the bend middle, if there is no bend
before and there — decision M6 2026-10-24, so the file sounds like the
playback) and builds the .mid file itself from the clips (not through the
MIDI render of the engine, which would run through the graph): type 1, 960
ticks per quarter, song time → ticks through the tempo track
(`getPPQTime`), tempo and time signature from it (so from the sections), one
file track per MIDI track; material across section borders is cut only at
the range of the export.

## Automation

Parameters over song time (`source/Automation.{h,cpp}`, ops in
`ops/Automation.cpp`). Every target has an API id; behind it hang engine
parameters with their `AutomationCurve` — in the edit, so per tree node
(branches inherit):

- `t<i>.volume` (dB −100..6) and `t<i>.pan` (−1..1): the VolumeAndPan fader of
  the track, at the end of its own chain (`faderTrackOf`). If the chain
  changes, the curve moves along. A MIDI lane has no fader of its own
  (`faderTrackOf` returns that of its track) and is therefore not in the
  lists (`listAutomatable`, `automation`, `state.automation`); audio lanes
  (takes) have their own.
- `g<N>.volume` / `g<N>.pan` (since 2026-10-24, decision G2
  gruppen-submix): the fader of a group, after its own chain
  (`groupFaderOf`); it moves with it as with tracks (`syncFaders`,
  `parkFader`), with curve and modifier. Ids only, no names.
- `p<N>.wet` (0..1): rack wet, dry = 1 − wet (two curves).
- `p<N>.<Parametername>` (normalized 0..1): linked instances get the same
  curve (like `setParameter`).
- `edge:<von>><nach>` (level 0..1): gain of the AuxSend. Edge on/off over time
  = step between 0 and level — the graph stays structurally the same,
  switching is click-proof and render-proof.
- `feedback:<von>><nach>.level` / `.delayMs`: AutomatableParameters of the
  `dawdFeedbackReturn` (they hang on the old CachedValues — old edits keep
  loading; set only through `setParameter`, a CachedValue set directly does
  not reach the parameter).

Points `{time, value, curve: linear|step}` in API units; for
`p<N>.<Parametername>` instead of `value` also `real` (displayed number in
the unit of the parameter, like `setParameter`), `resolveAutomationReals`
converts to `value` before checking — the node action keeps `value`. In the
curve `step` becomes a hold point at the time of the next point,
`readAutomation` folds it back. `curve: bezier` with `bend` -1..1 (not 0;
`bend` alone means bezier, since 2026-12-04) is the engine's point curve:
the ramp to the next point bends in the engine's parameter range (> 0
changes late, < 0 early, beyond ±0.5 with flat ends). `readAutomation` adds
`shape` — 15 values of the bent ramp at 1/16 .. 15/16 from
`AutomationCurve::getValueAt`, in API units — and the lane draws it, so the
frontend does not repeat the engine's curve math (only a preview while
dragging). Patch `tracktion-automation-bezier-render` makes playback and
render bend the same way (`docs/engine-bewertung.md`). When a section op
cuts a bent ramp, the cut point is straight and the piece before keeps its
bend over the shorter span (close, not identical). `setAutomation` replaces all points (node
action process, follow-up calls on the same target through `coalesce` —
compares `param`). Structure changes over time (a module is added) stay a
matter of the tree nodes. `treeCompact` updates track ids in `param`.
Automation runs across section borders; the section ops cut, move and copy
it like clips (section "Sections as time ranges").

**Modifier per target** (`setModifier`/`clearModifier`, same ids): a
`te::LFOModifier` (`type: lfo`, default) or `te::StepModifier` (`type: step`,
since 2026-10-24, decision L2) of the engine, added to the curve (the engine
adds the swing normalized to the base or curve value). The engine also has
random, envelope follower, breakpoint and MIDI tracker; unidaw uses only LFO
and step (other types are an error). At most one modifier per target:
without `type` the existing type stays, a different type replaces it (new
modifier with the defaults of the type, `depth` stays). The modifier lies in
the ModifierList of the track that carries the parameter (fader track,
module track, group bus, source track of the edge), the assignment in the
plugin state (`MODIFIERASSIGNMENTS`) — both in the edit, so per node, undo
through the snapshots. Always synchronous with the transport: phase or step
come from the song time, the render is the same at the same time (rate in Hz
or as note value; note values are fractions of the bar as in the engine).
The engine computes bar values from tempo and time signature, sections need
nothing. `depth` = ± share of the control range, dry (= 1 − wet) gets the
opposite direction, linked instances the same assignment. Step: `steps` =
2..64 values −1..1 (limits of the engine; step k = base + steps[k] ×
depth), `rate` = length of a step (note value, new `1/16`) or steps per
second (Hz); the steps are in `stepData` of the modifier. If the fader moves
(`syncFaders`), the modifier moves along (`moveModifier`, same type and same
settings), with the set value without swing (`settleModifierBase` — the
current value swings, `getVolumeDb` & co. read it). Reading: `modifier` in
the description of a target, `state.modifiers`. Recipes take all settings
along as a `setModifier` step.

**Recording automation** (`automationRecord {mode}`, since 2026-12-04): the
engine records (`te::AutomationRecordManager`, mode per track, value changes
at the playhead, simplified at punch-out); unidaw only switches it on for
one pass and books the result. The mode (off | touch | latch | write, engine
semantics: touch ends 2 s after the last change, latch holds until stop,
write also overwrites every already automated parameter from play start) is
a session setting in `DawdContext::autoRecMode`, not in the edit. The Flow
UI button is one on/off switch that arms latch — a moved control replaces
its curve from the first move until stop, untouched curves stay (decision
[2026-12-05-automationsaufnahme-ein-knopf](docs/decisions/2026-12-05-automationsaufnahme-ein-knopf.md));
touch and write stay API modes. A pass
(`startAutomationPass`, in `play` before the transport starts) stores the
raw points of all targets, sets the mode on every track (without undo
manager) and `setWritingAutomation (true)`. During the pass every op that
sets a parameter with notification (`trackMix`, `setParameter`, `setWet`,
`groupMix`, so also UI and OSC) writes points; with a curve the engine
stops following it while the parameter records, so the move is audible.
The pass ends (`finishAutomationPass`) at `play` off or a restart, at
`automationRecord` with another mode, or through a 10 Hz watch when the
transport stopped by itself (song end): punch-out, writing off, track modes
removed, then per changed target (raw points of the first binding differ)
the old points back and the recorded ones as `setAutomation` through
`executeOp` — node action and undo as if written by hand, but without
auto-branch: the ops that moved the values already chose the node, the
curves belong to the node the pass ran in. If the edit changed during the
pass (checkout, undo), nothing is booked.
An op during the pass that auto-branches (since 2026-12-04; the first fader
value opens "Song: Mix", a plugin parameter the sound node of the track)
would load another edit and lose the pass. So `executeOp` asks
`autoBranchFor` with `dryRun` first; if a branch follows, the pass ends
before it and books what it has in the current node (as at stop, the
result carries `recorded`), the branch loads the new node, and a new pass
starts there at the old playhead and plays on. The op itself is then the
first change of the new pass: its curve lands in the node it created.
Test: `automation_record_branch_flow`.
Modules are plugins inside racks without an owner track: the engine patch
`tracktion-rack-automation-mode.patch` takes the mode of the track holding
the rack instance. Write punches in at play start with the set value of a
parameter (`tracktion-write-punch-in-set-value.patch`): the engine read the
base value, which follows the old curve once playback runs — under load the
old curve stayed. A plugin initialised during playback (graph rebuilt, e.g.
by a MIDI device scan) resets the recording status of its parameters while
the engine keeps their entries; the next move added a second, empty entry
and the flush timer crashed unidaw (stop and song end then seemed dead).
`tracktion-automation-record-one-entry.patch` keeps one entry per
parameter. Test: `automation_record_rescan_flow`.

## OSC remote control

Live playing through OSC. `source/Osc.{h,cpp}`, op `oscSettings`
(`ops/Osc.cpp`). Decision: address scheme and network
(`docs/decisions/2026-10-26-osc-fernsteuerung.md`).

- **Receiving**: UDP, own thread (`OscListener`) with `DatagramSocket` and a
  small OSC 1.0 parser (`parseOsc`: messages, bundles, arguments i f s d h T
  F) — JUCE's `OSCReceiver` does not name the sender, its parser is not
  public; the message types come from `juce_osc` (part of the engine, no new
  dependency). Off by default; on only through `oscSettings {enabled: true}`
  (UI: section OSC of the settings dialog). Binds only to `address`, default `127.0.0.1` — an
  address of the machine or `0.0.0.0` opens the port to the network; this
  must be set explicitly.
- **Sender**: packets only from 127.0.0.1 (always) and the IPv4 addresses in
  `allow` (`oscSettings {allow: [...]}`, default empty = only this machine;
  IPv6 does not listen). The receiving thread drops all others before
  parsing, it counts them (`rejected`, `lastRejected`), nothing else — no
  entry in the message queue. Without port reuse (JUCE sets `SO_REUSEADDR`
  for UDP): a busy port is an error, two instances do not share a port.
  Setting in `osc.json` in the `--config` folder (enabled, address, port,
  allow), the start listens again; a change reopens the port.
- **Thread**: the receiving thread only reads, filters and parses; the
  messages arrive through `callAsync` on the message thread (like the HTTP
  commands). If an op with a nested message loop is running there (preset,
  plugin loading), the message waits (`ctx.load` busy, 10 ms timer) — never
  in the middle of an op. Nothing in the audio thread.
- **Addresses** (fixed, no generic op pass-through): `/unidaw/play`,
  `/unidaw/stop` (without argument or number; 0 = button released, ignored),
  `/unidaw/play/from <s>`, `/unidaw/loop <0|1>`, `/unidaw/section/<name>` and
  `/unidaw/marker/<name>` (play from there; names case-insensitive),
  `/unidaw/track/<name|index>/volume <dB>` | `fader <0..1>` | `pan <-1..1>` |
  `mute <0|1>` | `solo <0|1>` (`trackMix`),
  `/unidaw/plugin/<module>/<parameter> <0..1>` (`setParameter` normalized).
  OSC forbids spaces in addresses: `_` stands for a space (first the name as
  written, then with spaces). Bundles are run in order, time stamps ignored.
  `oscSettings` returns the list (`addresses`).
- **fader 0..1**: the same curve as the mixer fader of the UI — linear in dB
  from -60 to +6, 0 = -100 dB (off). In C++ only `faderDb` in `Osc.cpp`, in
  the UI only `MX_FLOOR`/`MX_TOP`/`mxDbOf` in `flow.html`; `osc_flow` reads
  the values from `flow.html` and checks OSC against them (0, 0.25, 0.5, 1).
- **One way**: every address becomes a command and runs through `executeOp`
  — guards, version, auto-branch, node action, undo, autosave and
  `events.jsonl` as with the UI; the command carries `osc: <address>`.
  Errors (unknown address, wrong argument, no edit, error of the op) count in
  `failed` and are in `last`; those before the op also in unidaw.err.
- **Faders** (volume, fader, pan, plugin parameter): bundled per address, the
  last value every 60 ms (like `mxSlider` of the UI); buttons at once and
  with everything that arrived before. A gesture (values with pauses under
  1 s) is one undo step (section Undo/redo).
- **Security**: OSC has no login (only the sender list), so only transport,
  mix and parameters — no op that reads or writes files, opens projects,
  renders, loads plugins or ends the daemon. More only through the HTTP API
  (127.0.0.1).
- No back channel (2026-10-26: do not build): status through `oscSettings`
  (received, ran, failed, rejected, last, lastRejected).
- Auto-branch as with the UI (2026-10-26: leave it, observe first).

## Push 2 controller

Ableton Push 2 on USB as a controller. `source/Push2.{h,cpp}`, op `push2`
(`ops/Push2.cpp`, family session, like `oscSettings` without node action
and undo; reading without values leaves `version` alone). Decision:
[2026-12-05-push-2-controller](docs/decisions/2026-12-05-push-2-controller.md).
MIDI numbers from the maker's public "Push 2 MIDI and Display Interface
Manual" (rev. 1.1, figure "MIDI Mapping").

- **Ports**: on by default (`push2.json` in `--config`: `enabled`, `port`).
  Auto opens every MIDI input whose name contains "Push 2" and the
  outputs of the same name (LEDs), and sends the sysex "set MIDI mode:
  Live port" (`F0 00 21 1D 01 01 0A 00 F7`). `port` names one input
  instead. A timer looks every 2 s (plugged in/out). Own `juce::MidiInput`/
  `MidiOutput`, not the engine's devices; the engine's physical Push 2
  input is hidden as a normal input (`push2OwnsInput` in `inputAllowed`).
  A test instance (`--interface-sim`) offers only the loopback, opens it
  only when `port` names it, and never sends LEDs into it (they would
  come back as pad presses).
- **Pads** (notes 36..99, bottom left 36, 8 per row): note = lowest note
  (36, Octave buttons ±12, 0..84) + 5 per row + 1 per column, velocity as
  played; the note off plays the pitch of its note on. Channel pressure
  and the touch strip (pitch bend) go along. Into the virtual MIDI input
  "unidaw Push 2" of the engine (`createVirtualMidiDevice`, kept in
  `Settings.xml`), whose only target is the selected track (monitor on,
  `mergeRecordings` off). From the MIDI thread straight into the device
  while the audio graph runs; otherwise the message thread builds the
  graph first (released after 20 s idle) and plays the note then. A pad
  counts as audio use (`lastAudioUse`).
- **Selected track**: name (stable address), default the first MIDI
  track; lanes are no target. Buttons under the display (CC 20..27, bank
  of 8), arrows left/right (CC 44/45), `push2 {track}` and the "Pads
  play" field. The assignment is in the edit; a timer (250 ms) puts it
  back after a new graph, an edit switch or a selection, not during a
  recording (record moves it to the take lane and back). A record from
  the UI with Push 2 connected records the pads too; without a connected
  Push 2 the leftover assignment does not count (`push2PadsIdle` in
  `record`).
- **Buttons → ops** (message thread through `callAsync`, then
  `executeOp`; the command carries `push2`): Play (CC 85) play/stop, stops
  a recording; Record (CC 86) `record {type: midi, section: section under
  the playhead, track}` or stop; Undo (CC 119), with Shift (CC 49) redo;
  Mix (CC 112) / Device (CC 110) switch the encoders; Page (CC 62/63) next
  8 knobs; arrows up/down (CC 46/47) next module of the track's own chain.
  Button release (value 0) is ignored. Not into the middle of an op with
  a nested message loop (`ctx.load` busy: later).
- **Encoders** (CC 71..78, relative: 1..63 right, 127..64 left): Mix = 1
  volume (0.25 dB per step, -100..6), 2 pan (0.01); Device = the 8 knobs
  of the page (1/200 of the range per step, `setParameter` normalised,
  names by `parameterLabels`). The value of a gesture starts from the set
  value (`faderSetDb`, current normalised value), bundled per target every
  60 ms; `push2: "push2:<target>"` is the undo merge key, so one gesture
  (pauses under 1 s) is one undo step. If the first value opens a node
  (auto-branch, another edit) while playing, `executeOp` starts playback
  again at the playhead before the guided step looks at the state.
- **LEDs** (palette indices of the default palette): pads C blue (125),
  others dark grey (124), held green (126), black without a selected MIDI
  track; Play green while playing, Record red (127) while recording,
  track buttons white (122) selected / grey / black without a track,
  white buttons (Mix, Device, arrows, page, octave, undo) 16 or 127.
  Only changes are sent; on closing everything goes dark. `push2` reports
  them as `leds {pads[64], buttons{cc: value}}`.
- `push2` reply: `enabled`, `port`, `connected`, `inputs`, `outputs`,
  `ports` (candidates), `track`, `trackIndex`, `mode`, `lowNote`,
  counters (`received`, `notes`, `ran`, `failed`), `last`, `leds`; in
  Device mode `module`, `page`, `parameters`; `display` (below). UI: audio
  popover, rows "Push 2" (On/Off, port, "Pads play", status line
  `#push2Status`, display preview `#push2Display`).
- **Display** (`source/Push2Display.{h,cpp}`; decision
  [2026-12-05-push-2-display-ueber-usbfs](docs/decisions/2026-12-05-push-2-display-ueber-usbfs.md)):
  960 x 160 pixels over the device's own USB bulk interface (vendor
  0x2982, product 0x1967, interface 0, endpoint 0x01 — the maker's manual,
  chapter "Display Interface"). unidaw writes it through the Linux usbfs
  (`/dev/bus/usb/BBB/DDD`, ioctl `USBDEVFS_CLAIMINTERFACE`/`USBDEVFS_BULK`),
  without a USB library; the device is found in `/sys/bus/usb/devices`
  (looked for every 2 s while Push 2 is on, never in a test instance).
  Access needs the udev rule `dawd/udev/60-unidaw-push2.rules` (`uaccess`);
  without it `display.error` says so. Content (`Push2DisplayContent`, built
  on the message thread every 120 ms): top track, "Mix" or module and page
  ("4OSC  1/9"), transport PLAY/REC/STOP; per encoder column (120 px) name
  and value (Mix: Volume in dB, Pan C/L n/R n; Device: `parameterLabels` and
  the parameter's own text with its unit); the column of a touched (notes
  0..7) or just turned encoder (1.5 s) is blue; bottom the tracks of the
  buttons under the display, the selected one light. Rendered with JUCE
  Graphics into an RGB image (system fonts), encoded as frame: 16-byte
  header, 160 lines of 1920 bytes BGR565 little endian + 128 filler bytes,
  XOR E7 F3 E7 FF per line (`push2EncodeFrame`). A thread of its own writes
  it in 16 KB chunks (the write blocks); a newer frame replaces one not yet
  sent. Sent on change and at least every 500 ms (without a frame for 2 s
  the device turns the display black). A failed write = unplugged: closed,
  looked for again.
- `push2 {display: "png" | "frame"}` (read-only): the reply's `display`
  (`connected`, `framesSent`, `error`, `track`, `title`, `transport`,
  `encoders [{name, value}]`, `focus`, `tracks`, `selected`) with `png`
  (base64 picture) and for `frame` also the whole USB frame in base64 —
  what the test `push2_display_flow` decodes without a device. The UI
  polls `display: "png"` every 500 ms while the settings dialog is open.

## MIDI-Learn

A knob or fader of any MIDI controller (CC) moves an automation target.
`source/MidiLearn.{h,cpp}`, op `midiLearn` (`ops/MidiLearn.cpp`, family
session, guard `no tree / no edit`; reading without `learn`/`map`/`unmap`
leaves `version` alone). Decision:
[2026-12-05-midi-learn-je-song](docs/decisions/2026-12-05-midi-learn-je-song.md).

- **Targets**: the ids of `listAutomatable` — `t<i>.volume`, `t<i>.pan`,
  `g<N>.volume`, `g<N>.pan`, `p<N>.wet`, `p<N>.<parameter>`,
  `c<N>.<parameter>`. Edges and feedback are refused. A track target is
  kept by the track name (indexes shift); a renamed or deleted track
  leaves the assignment `missing` (learn it again).
- **Per song**: `<project>/midi-learn.json` (`mappings [{port, channel,
  cc, track?, param}]`), valid in every node of the song; no node action,
  no undo, the edit stays untouched. A CC (port, channel, number) moves
  one target, a target has one CC: a new assignment replaces both.
  `channel` 0 and `port` "" (only via `map`) match any.
- **Learning**: `learn {param}` arms; the next CC on any input becomes the
  assignment with its port and channel (its value moves nothing);
  `learn false` stops. Opening another song meanwhile ends it.
- **Ports**: own `juce::MidiInput`s, open only while learning or while the
  open song has assignments; every input unidaw may use (a test instance
  only the loopback), not the port of a connected Push 2
  (`push2OwnsInput`). A timer looks every 2 s (plugged in/out, song
  switched). Only CCs count; absolute values 0..127 (relative encoders
  are not supported).
- **Value → op** (message thread through `callAsync`, then `executeOp`;
  the command carries `midiLearn: "midiLearn:<id>"`): volume like the UI
  fader (0 = off, 1..127 linear from -60 to +6 dB) through `trackMix`
  (track by name) or `groupMix`; pan with 64 = middle; `p<N>.wet` through
  `setWet`; parameters normalised 0..1 through `setParameter`. Bundled
  per target every 60 ms, not into an op with a nested message loop. The
  merge key makes one gesture (pauses under 1 s) one undo step; across an
  auto-branch `executeOp` keeps playback running (as for Push 2). With
  `automationRecord` armed the engine records the move as a curve
  (section Automation recording).
- `midiLearn` reply: `learning` (id or null), `mappings [{param, track?,
  label, cc, channel, port, missing?}]`, `inputs`, counters (`received`,
  `ran`, `failed`), `last` (`{learned}` or the last op). `state.midiLearn`
  = the mappings. UI: button "MIDI" in every automation lane — click,
  move a control (red, pulsing while learning; the UI asks every 300 ms);
  assigned it shows "CC<n>", a confirmed click removes it.

## Mackie Control

A controller in the Mackie Control Universal (MCU) protocol, built on the
control surface profiles of the engine. `source/Mackie.{h,cpp}`, op
`mackie` (`ops/Mackie.cpp`, family session, like `push2` without node
action and undo; reading without values leaves `version` alone).
Decisions:
[2026-12-05-mackie-control-engine-profile](docs/decisions/2026-12-05-mackie-control-engine-profile.md),
[2026-12-06-mackie-extender-and-main-fader](docs/decisions/2026-12-06-mackie-extender-and-main-fader.md)
(extenders, master fader, op `mainMix`).

- **Engine side**: `dawd/CMakeLists.txt` sets
  `TRACKTION_ENABLE_CONTROL_SURFACES=1`; `DawdEngineBehaviour::
  getDesiredControlSurfaces` starts none of the engine's own profiles (the
  default would start all). `mackieStartup` sets
  `ExternalControllerManager::isVisibleOnControlSurface` (channels = user
  tracks without lanes, in song order) and adds one `UnidawMcu` (derived
  from `te::MackieMCU`) with `addController`. The engine's
  `ExternalController` keeps input and output in the engine settings of
  `--config` and hands the messages of its input to the profile. A port in
  use is hidden from the normal inputs (`mackieOwnsInput` in
  `inputAllowed`), except the loopback.
- **Edit**: the controller follows `ctx.edit` every 60 ms and before every
  message (`syncEdit`: node switch, undo, other project). A controller
  created after the edit was attached gets it through
  `currentEditChanged` — the engine hands the edit to its controllers only
  when it changes; the tick syncs again after its ops ran (an auto-branch
  deletes the old edit). The engine handed a new edit only to controllers
  with an input: one without (an XT whose input was just set to none) kept
  the deleted edit and read it in its refresh timer — SIGSEGV. Patch
  `tracktion-controller-edit-all-devices.patch` hands it to every
  controller (test `mackie_xt_stale_edit_flow`).
- **Extenders (XT)**: `mackie {extenders: 0..3}` adds or removes
  `te::MackieXT` controllers (device index 1..3, own input and output,
  ports kept per XT like the MCU's, the number in the engine setting
  `xtCount`). The engine registers each with the MCU, which then has
  `8 * (n + 1)` fader channels: an XT hands its messages to
  `acceptMidiMessageInt` with its device index, channel = 8 × device +
  strip, and the MCU sends to an XT through `sendMidiCommandToController
  (device, …)`. Bank buttons move by all faders at once (engine).
  `mackie {xt: k, input?, output?}` sets the ports of XT k like those of
  the MCU. One port, one device: a port another of them uses is an error
  (the engine would take it away silently). Removing an XT clears its
  ports first. The tick also runs when only an extender is connected.
  The engine starts an XT 100 ms after its ports change and writes its
  start text over the whole display; the XT's own device update has no
  channels, so the names would not come back. `UnidawXt` (subclass of
  `te::MackieXT`) clears the names on each start, and the next tick
  sends them again (`mackie_sim_flow`: the XT display still shows the
  names one second later).
- **Incoming → ops** (`acceptMidiMessageInt`, queued, run on the next
  tick when the load state is not busy; the command carries `mcu`):
  fader (pitch bend ch 1..8, top 0x3f70) → `trackMix {track: name,
  volumeDb}` on the UI fader curve, newest value per gesture; fader touch
  (notes 0x68..0x6f) release ends the gesture; master fader (pitch bend
  ch 9, MCU only; touch 0x70) → `mainMix {volumeDb}`, key
  `mcu:main:volume:<n>`; `mcu:
  "mcu:<track>:volume:<n>"` is the undo merge key and makes `executeOp`
  play on across an auto-branch. V-Pot (CC 0x10..0x17) → pan 0.02 per
  step from the set value (pause 1 s = new gesture). Solo (notes
  0x08..0x0f) / Mute (0x10..0x17) → `trackMix` toggled on the state when
  the op runs. Play (0x5e) = play/stop, Stop (0x5d), Record (0x5f) =
  `record {on, section under the playhead}` or stop. A press is velocity
  ≥ 0x40. Bank/Channel (0x2e..0x31) and the device-ready sysex go to the
  engine; everything else is ignored (`ignored` counter).
- **Outgoing**: `moveFader`/`movePanPot` are overridden to send the value
  of `faderTrackOf` (`faderSetDb`/`faderSetPan`) instead of the track's
  own volume plugin; the tick calls them for all channels (8 per device).
  `moveMasterLevelFader` sends the volume of Main (`mainBusTrack`), not
  the engine's master volume (that stays at 0 dB). Track names
  changing → `updateDeviceState` (display, faders, LEDs). Mute/solo LEDs
  only on a change (`ledSent`, cleared in `initialiseDevice`) — the engine
  resends all of them on every transport update.
- **Letting go of an output** (`input ""` or another output):
  `releaseOutput` sends the note-offs of the lit LEDs and CC 123/121 at
  once. The engine keeps every LED note sent as a sounding note of the
  port and would send them at the next stop or edit change of the port —
  on the loopback in a later test without the MIDI lock (`mackie_flow`
  checks that nothing reaches 14:0 after off).
- **Echo filter** (only when input and output are the same Midi Through
  port of that device, i.e. a test instance): every fader, mute/solo and
  transport message sent is remembered with its device index; an
  incoming message from the same device equal to one of them that
  arrived less than 1.5 s after it was sent is dropped (`echoes` counter) but not consumed — the loopback
  can bring it back twice. The age counts to the arrival (time stamp of
  the MIDI input thread), not to the moment the message thread handles
  it: under load the message thread can be busy for longer than 1.5 s,
  and the echo of the Play LED would press Play again. A note on with velocity 0 comes back through
  the ALSA/UMP path as velocity 1, which the press threshold covers.
- `mackie` reply: `input`, `output`, `connected`, `inputs`, `outputs`
  (candidates; a test instance only the loopback), `bank`, `extenders
  [{xt, input, output, connected, firstChannel}]`, `channels [{channel,
  track, faderOut (14-bit value last sent), volumeDb, pan}]` (8 per
  device), `master {volumeDb, faderOut}`, counters (`received`, `ran`,
  `failed`, `ignored`, `echoes`), `last`. `input` without `output` takes
  the output of the same name; `input ""` switches off. UI: rows "Mackie
  in / Mackie out", "Extenders" (`select[name=mackieExtenders]`), per XT
  "XT k in / out" (`mackieXt<k>Input`/`Output`) and the status rows
  (`#mackieStatus`, one per XT) in the section Controllers of the settings dialog; the
  Main fader `#mxMainFader` in the Main strip of the Mixer tab. Test
  projects and guides `mackie-control` and `mackie-extender`; test
  `mackie_flow`. Not mapped yet: plugin and send modes.
- **`mainMix {volumeDb?}`** (`ops/View.cpp`, family view): the volume
  plugin of the Main bus track — the sum of all tracks before the device,
  in the render, `analyze` and live alike. −100..6 dB like `trackMix`;
  without a value only read. Process action "Song: Mix" (coalesced like
  `groupMix`), one undo step. `state.main {volumeDb}`.
- **Simulator without a device**: `tools/mackie_sim.py` (Python standard
  library, alsa-lib via ctypes) opens the ALSA port "unidaw Mackie Sim"
  (input and output) and a control page on `http://127.0.0.1:7480/`:
  display, V-Pot rings, Rec/Solo/Mute/Select and transport LEDs, motor
  faders as sliders (touch on press, release at the end — one gesture),
  the master fader (pitch bend channel 9, touch note 0x70). Choose the
  port under "Mackie in". `--extenders n` (0..3) adds n extenders with a
  port each ("unidaw Mackie Sim XT k", device-ready sysex with 0x15,
  display sysex 0x15), 8 strips and a display each on the same page —
  choose them under "XT k in". `--port 14:0` connects to the loopback
  instead and drops its own echoes (sent message, same bytes, within 1.5 s,
  once). Its ALSA client keeps 2000 incoming events instead of the default
  200: unidaw starts the MCU with about 400 cells (LEDs, start text, then
  the track names), and a reader late under load lost the last ones — the
  display kept the start text. What is lost anyway counts in `overruns`
  of `GET /state`. A port belongs to one device in unidaw, so on the loopback only
  one device of the simulator is on it (at the start the MCU), `POST
  /attach {xt}` switches (0 = MCU). JSON API of the page: `GET /state`
  (MCU at the top level, `extenders [...]`, `attached`, `overruns`), `POST /press`,
  `/fader` (channel 9 = master), `/vpot`, `/ready` (device-ready sysex: the
  engine sends display, faders and LEDs again), each with `xt` for an
  extender; POST only with `Content-Type: application/json` and a local
  `Host`. Test `mackie_sim_flow` walks the guides `mackie-control` and
  `mackie-extender` with it on the loopback.

## License and source code (About)

AGPLv3 § 13: unidaw serves the flow UI over HTTP, users over the network are
offered the source code. Op `about` (`ops/Session.cpp`, read-only) returns
`name`, `appVersion` (from `project()` in `dawd/CMakeLists.txt`; `version`
stays the state of the edit as in every reply), `license` (`AGPL-3.0`),
`licenseName`, `licenseUrl`, `sourceUrl` and `thirdParty`.

- `sourceUrl` comes from the build: cache variable `UNIDAW_SOURCE_URL`,
  default the public repo (equal to `homepage` in `mcp/manifest.json`, the
  test checks that). A fork sets `cmake -DDAWD_SOURCE_URL=<its repo>`; if
  empty, the UI says that the build names no link.
- `thirdParty` is `THIRD_PARTY_LICENSES.md` of the repo root, written as
  bytes into the generated header `DawdAbout.h` at configure — no path into
  the source folder at run time. If the file changes, configure runs again.
- UI: button ⓘ on the right of the header bar, dialog `aboutDlg`.
- Test: `about_flow` (fields, version equal to `project()`, text equal to the
  file, read-only, UI marker).

## Rebuilding a sound

`matchSound` and `tuneSound` (`ops/SoundMatch.cpp`). The reference is only a
measuring target, its audio is never used (decision 2026-10-18): the sound
is rebuilt with own sound generators.

- **Reference** is measured once (`measureSoundReference` in `Voice.cpp`,
  like `describeTimbre` without timeline): notes (basic-pitch, merged),
  sound, CLAP vector. Detected notes without a root (root more than 35 dB
  below the strongest partial — difference tones in chords) are dropped;
  notes that reach up to 150 ms into the next onset end before it (only
  without glide in the reference). `notes` replaces the detected notes (list
  in seconds from the reference start or `{track, section | from}`).
- **Throw-away edit** (`Bench`): `Edit::createSingleTrackEdit`, one track
  with one MIDI clip (the notes, 120 BPM from 0) and the plugin as a copy
  (state of the module without automation, or newly resolved for catalogs,
  `newPluginState`). The project stays untouched; VST3/LV2 run through the
  sandbox like any instance (one instance per job, host group "per plugin").
  Render like clip FX through `renderWithParams` (32 bit float, 44.1 kHz).
  Velocity from the level at the onset, divided per onset by the number of
  notes starting at the same time (chords are louder, not played harder).
- **Measuring the candidate** (`measureSoundCandidate`): sound on the notes
  of the reference (`describeTimbre` with their `Voice`), glide from the own
  note detection, CLAP. Distance from six parts, each 0 (equal) … 1 (clearly
  different) … 3: `clap` (1 − similarity) / 0.3; `envelope` mean level
  difference per 10 ms (level relative to the 95th percentile, loud places
  count more, best offset up to ±80 ms) / 8 dB; `spectrum` mean difference
  of the third-octave bands of the long-term spectrum / 6 dB (strong thirds
  count more as in `envelope` — otherwise weak thirds from the crosstalk in
  the stem outvoted the main range, field test remix-1); `motion` movement
  of the brightness without fixed offset / 0.3 oct; `stereo` correlation /
  0.5 and side−mid / 12 dB; `glide` share of gliding legato transitions /
  0.5. Weights 0.2/0.25/0.25/0.1/0.1/0.1; thresholds and weights chosen, not
  calibrated. `worst` names the three parts with the largest contribution
  with the values of both sides.
- **Level protection** (2026-10-29, field test remix-1: high-pass 73 → 1046
  Hz on the bass, −51 instead of −19 LUFS, counted as closer and was set):
  both profiles carry the power per third, averaged over the loud 10 ms
  windows (absolute, independent of pauses). Main range = thirds of the
  reference up to 10 dB below its strongest; `levelVsReference` = level in
  it against the reference. A loss below a base by more than a tolerance
  counts as part `level` ((loss − tolerance) / 6 dB, at most 3, weight 0.25
  on top, not in the mean). matchSound: base reference, tolerance 18 dB.
  tuneSound: base the quieter of start sound and reference, tolerance 3 dB;
  a result more than 3 dB quieter than the start sound comes with a hint,
  more than 6 dB is not set (the command is in the result, UI "Apply
  anyway"). Thresholds chosen.
- **Different rhythm** (`notes` of a remix): `reference.rhythmMatch` = share
  of the onsets with a partner within 70 ms (both directions, the smaller);
  below that `compare: "auto"` (default, decision 2026-10-29) compares only
  the sound, with a hint; `"all"` forces the time axis, `"sound"` the sound;
  the result names `compare`. Sound only: `envelope` from attack/release
  (ratio, factor 4 = 1) and sustain (/ 8 dB) per note, `motion` from the
  darkening within the tone (`noteSweepOct`); the reference on its detected
  notes (`refOwn`), the candidate on those it plays. If the reference holds
  its notes legato, its attack is missing — `envelope` then drops out. A
  mixed reference (`layers` ≥ 2, pulse or chord layer) and a nearest hit that
  sounds like a bass unlike the own sound (CLAP class) each give a hint.
- **matchSound**: candidates = current sound of the module, plus the catalog
  entries most similar by CLAP (`findPresets {like}`), filled up in the order
  of `listPresets`; without a module the catalogs (rendered grouped by
  plugin). Program presets in the throw-away edit by name if the number does
  not fit.
- **tuneSound**: 3–6 parameters — given or by profile: per parameter, which
  parts its measured effect moves (attack/tail → envelope, brightness →
  spectrum + motion, low/high → spectrum, width → stereo; strength per
  measure from its ratio: from 5 → 1, from 2 → 0.7, otherwise 0.5; needs apply
  if the switch is on at all), chosen greedily (what a chosen parameter
  moves counts half afterwards). Without profile effect by the name.
  Excluded are level/tuning (`notTimbre`) and switches/rhythm (`isSwitch`).
  Coordinate search in the normalized space: per parameter ±step (0.25,
  halved after a round without gain, stop below 1/64), a stepped control with
  the same text costs no render; budget of renders and seconds. At the end
  **one** `setParameter` through `executeOp` (one undo step, auto-branch as
  by hand), only if the distance drops by more than 0.01 and edit and module
  are still the same.
- **Jobs in steps on the message thread** (`Jobs.h`: `JobWork`,
  `onMessageThread`): the engine is not thread-safe, so every render with its
  measurement is its own message (`callAsync`); commands of the UI and agents
  run in between. The state (with the throw-away edit) belongs to the job and
  dies with the `JobList` before the engine; the messages hold only a
  `weak_ptr`. `jobStatus {wait}` waits on the thread of the connection; in
  `batch` it answers at once for these jobs.

## Securing the localhost API

The API listens only on 127.0.0.1, but any website in the browser of the
user can send requests there (simple POST, DNS rebinding). So
`HttpServer::refuse` (`source/HttpServer.h`) checks every request before the
route (2026-11-18):

- **Host** only `127.0.0.1:<port>` or `localhost:<port>` (port of the
  instance); if it is missing or different: 403 `forbidden host`. This stops
  DNS rebinding — also for `GET /ui` (the page carries the token),
  `/audio` and `/video`.
- **Origin** is missing (scripts, MCP, curl) or is `http://127.0.0.1:<port>`
  or `http://localhost:<port>` (the own UI); any other, also `null`: 403
  `forbidden origin`.
- **Token** at every POST (`/command`, `/upload`): header `Authorization:
  Bearer <token>`, otherwise 401 `missing or wrong token`. GETs (`/ui`,
  `/health`, `/progress`, `/audio`, `/vendor/`) need none — `<audio src>`
  cannot send a header.
- **Token per session**: from `UNIDAW_TOKEN` (starter, test suite),
  otherwise 32 random bytes from `/dev/urandom` (64 hex characters). After
  listening, unidaw writes it to `<config>/api-token-<port>` (0600; a second
  start on a busy port does not overwrite the file of the running instance)
  and deletes the file on exit.
- **UI**: `GET /ui` puts the token into the page as `<meta
  name="dawd-token">`, `flow.html` sends it with every command and upload
  (`AUTH`). A foreign page cannot read the reply (same origin, host check).
- **Clients**: `mcp/unidaw_mcp.py` reads `UNIDAW_TOKEN`, otherwise
  `~/.config/unidaw/api-token-7400`, anew for every command (after a restart
  the new token applies); 401/403 come back with the reason as the result.
  Suite and tools that start their own instances set `UNIDAW_TOKEN`
  (`tests/run_tests.py`, `tools/profile_plugin.py`,
  `tools/remeasure_all.sh`, `tools/ui_replay/`, `bench/sandbox/`). By
  hand:

  ```
  curl -s -X POST -H "Authorization: Bearer $(cat ~/.config/unidaw/api-token-7400)" \
    -d '{"op":"ping"}' http://127.0.0.1:7400/command
  ```

Test: `api_guard_flow`.

## Agent chat

The Flow UI has a chat with an agent (dock tab Agent): unidaw starts the
agent CLI the user has on the computer and connects it to the unidaw MCP
server of the same instance — no API key in unidaw, the CLI brings its own
sign-in (decision
[2026-12-06-agent-chat-local-cli](docs/decisions/2026-12-06-agent-chat-local-cli.md);
OpenCode as the second CLI:
[2026-12-07-agent-chat-opencode](docs/decisions/2026-12-07-agent-chat-opencode.md)).

- **Detection** (`detectAgentClis`, `source/AgentCli.cpp`): `claude` and
  `opencode` in PATH and `~/.local/bin` (a unidaw started from the desktop
  or as a service often lacks it in PATH), anew on every `agentStatus`.
  Without a CLI the reply carries the install hints, which the tab shows.
  `agentStart` without `cli` takes the first installed one (Claude Code
  first). Another CLI needs its own adapter (stream format, MCP
  configuration).
- **Start** (`agentStart {cli?}`): writes `<config>/agent/mcp-<port>.json`
  (server `unidaw`: python3 with `resourceDir ("mcp")/unidaw_mcp.py`, env
  `UNIDAW_PORT` and `UNIDAW_CONFIG` — the server reads the session token
  from `<config>/api-token-<port>`, no token in the file) and starts one
  process per chat in `<config>/agent/`: `claude -p --input-format
  stream-json --output-format stream-json --verbose --strict-mcp-config
  --mcp-config <file> --tools "" --allowedTools
  mcp__unidaw__unidaw_command,mcp__unidaw__unidaw_ops --permission-mode
  dontAsk --append-system-prompt <how to use unidaw>`. No built-in tools,
  only the unidaw tools; what would ask is refused. `unidaw_ops` because
  Claude Code cuts long MCP tool descriptions (limit
  `CLAUDE_CODE_MAX_MCP_DESCRIPTION_LENGTH`): the op list in the
  description of `unidaw_command` reaches the agent cut off, so it
  looks ops up there (section Tools).
  The system prompt makes `state` the first call, says that ops are never
  guessed (no `listTracks`, `help`) and names the common ops with their
  parameters (`trackMix`, `addPlugin`, `setParameter`, `play`). It also
  makes the agent work like a producer: act at once on a clear request
  (the chat shows every change of the step with "Undo this step", so no
  asking for permission), ask one short question on an unclear one, say in
  one or two sentences what it changed.
  Own process group (`agentStop` ends the CLI with its MCP server),
  `PR_SET_PDEATHSIG` (the CLI ends with unidaw), stderr into
  `<config>/agent/<cli>-<port>.err`.
- **Start with OpenCode** (`agentStart {cli: "opencode"}`): writes
  `<config>/agent/opencode-<port>.json` (`mcp.servers.unidaw`: `type:
  local`, `command` [python3, unidaw_mcp.py], `environment` as above,
  `codemode: false`; `permissions`: `*` deny, then `unidaw_unidaw_command`
  and `unidaw_unidaw_ops` allow — the last matching rule wins) and starts nothing yet: OpenCode
  runs one process per message (`AgentLaunch.perMessage`), `opencode run
  --standalone --format json [--session <id>] <message>` with
  `OPENCODE_CONFIG=<file>` in the environment (read only with
  `--standalone`, mixed with the user's configuration), stdin closed. The
  first message of a session starts with the instructions (no flag for a
  system prompt); a message starting with `-` gets a leading space.
- **Messages** (`agentSend {text, context?}`; `context`: where the user
  asked, e.g. the search — it goes to the CLI as a line `[<context>]` right
  before the text, the `user` event carries it apart; the reply names
  `since` (agentStatus from there returns the events of this message) and
  `turn`): Claude Code — one stream-json user
  message per line on stdin; OpenCode — a new process with the message
  as argument. Refused while the last turn runs (`agent busy`).
- **Stream**: a reader thread turns the stdout lines into chat events with
  a running `seq` (at most 500 kept): `start`, `user`, `text`, `tool`
  (`name` without `mcp__unidaw__`, `input`, `op` — only for
  `unidaw_command`, a lookup with `unidaw_ops {op}` runs none), `toolResult` (`ok`
  from the reply of unidaw, `error`, `text` cut at 2000 characters),
  `done` (end of a turn, `ok`, `error`), `exit` (`code`, `error` = last
  stderr line unless stopped). Hooks, rate limits and the rest stay out.
  OpenCode (`handleRunJson`): `sessionID` of every event is the session,
  `text` → `text`, a finished `tool_use` → `tool` and `toolResult` (name
  without the leading `unidaw_` of `unidaw_unidaw_command`), `step_start`
  and `step_finish` stay out; the end of the process is `done` (exit 0 =
  ok, otherwise `error` = last stderr line) and the chat keeps running;
  `agentStop` adds `exit` (`code` 0).
  `agentStatus {since}` returns the events after `since` and `next`.
- **Project**: the chat ops are read-only for the project (no version, no
  log, no undo step, no node action). The ops of the agent arrive through
  the MCP server like those of any agent; the UI sees their version in the
  position poll and redraws (`liveRefresh`).
- **Changes per step**: every message opens a step of the chat (`turn`,
  counts up while unidaw runs; `user`, `done` and `exit` carry it). The MCP
  server of the chat runs with `UNIDAW_AGENT_CHAT=1` and adds `agentChat:
  true` to each command; `executeOp` takes the mark off and runs the command
  as the current step (`ctx.chatTurn`, nested batch commands inherit it). An
  op with an undo step books its step under the turn (`UndoStep::chatTurn`)
  and one change in `ctx.agentChanges`: `op`, `track` and `clip` by name,
  `plugin` and `pluginName` of the module, `param`, `section`, `node`,
  `version`. Ops without an undo step (reading, play, tree ops) are no
  change. `agentStatus` returns `turns` — per step with changes `changes`,
  `canUndo`, `undone` and `blocked` (`chatTurnSteps`, `source/Undo.cpp`).
- **Undo this step** (`agentUndo {turn}`): one `undo` with as many steps as
  the turn has — exactly its changes. Only while they lie on top of the undo
  history: the history is snapshots, undoing below a later change (by the
  user or a later step) would take that one back too, so it refuses with
  "other changes came after this step - undo them first". Further errors:
  `turn missing`, `no changes in step <n> of the chat`, `step <n> is undone
  already`, `the changes of step <n> are no longer in the undo history`
  (history cleared: test project, `treeOpen` …). Redo brings the changes
  back one by one.
- **UI**: tab Agent — CLI choice, Start/Stop (`#agentStartBtn`), Refresh,
  install hint, chat log (`#agentLog`: own messages, answers, one line per
  tool call — pulsing dots (`.wait`) while it runs, then ✓/✗; the last
  answer of a step with a line that ends in "?" — options may follow —
  stands out as a question (`.amsg.ask`, accent bar on the left); a plain
  answer does not), input (`#agentInput`, Enter sends; the log jumps to its
  end after sending). Polls
  `agentStatus` every 0.4 s while the agent works, otherwise every 2 s,
  only while the tab is open. After the answer of a step with changes a
  box (`.achanges`) lists them ("2 changes in this step"; a click on one
  marks its place again) with the button "Undo this step"
  (`.agentUndoBtn`, disabled with the reason as tooltip when `canUndo` is
  false). When a step ends, its places light up for 6 s (`.agentHi`):
  track row, mixer strip and routing row of the track (`data-name`), clip,
  module (`.slot[data-plugin]`, routing row, clip chip), section; the marks
  are put back after every redraw until they expire.
- Tests: `agent_cli_flow` (stub CLIs in PATH: `tests/agent_cli_stub.py`
  talks stream-json, `tests/agent_cli_stub_opencode.py` the events of
  `opencode run` with `--session`; both call unidaw through the MCP server
  from their configuration; tab with the CLI choice in
  headless Chromium via `tests/agent_chat_check.js`); test project and
  guide `agent-chat`. `agent_changes_flow`: changes and undo per step
  (box, marks and "Undo this step" in headless Chromium via
  `tests/agent_changes_check.js`); test project and guide `agent-changes`.
  `producer_chat_flow`: running op without its result, question and plain
  answer, the producer part of the system prompt (dots, box, "Undo this
  step" and the question in headless Chromium via
  `tests/producer_chat_check.js`); test project and guide `producer-chat`.
- **Showing the way**: the instructions tell the agent to answer "where /
  how do I …" also in the UI — `guidePlaces` names the places of the Flow
  UI, `guideStart {steps: [{place, track?, plugin?, from?, choose?,
  text}]}` highlights them (section "Guided steps", places) — one step per
  click, on the exact control (the + of a track's chain with the entry to
  pick, the matrix cell from a module or track into a module). Asked to do it, the agent does
  it with the ops it looks up in `unidaw_ops`. Test: `agent_highlight_flow`
  (the stub answers "Where …?" with `guidePlaces` and `guideStart`, "Show
  …" with one step per click, "Sidechain …" with `unidaw_ops` and
  `connect`); test project and guide `agent-highlight`.

## Several open projects

Several songs can be open at once (decision
[2026-12-05-mehrere-projekte-ein-aktives](docs/decisions/2026-12-05-mehrere-projekte-ein-aktives.md)).
Code: `source/ops/Projects.cpp`.

- **One active project** owns everything that runs in real time or on a
  device: transport, monitor, recording, armed inputs, plugin windows,
  automation recording pass, interface mix, audio rate, the session file
  and the autosave timer. The other open projects are **parked** in
  `ctx.parked` (`ProjectSlot`: edit, song tree, undo history, deleted
  clips, takes, listening mute). A parked edit has no playback context —
  it computes nothing.
- `treeOpen`/`treeSeed {dir, keepOpen: true}` park the active project
  (`parkActiveProject`: close plugin windows, stop, book a running
  automation pass, switch off monitor and arm, save, free the graph) and
  open the new one. Without `keepOpen` the old error stays ("tree already
  open … (treeClose first)"); a project that is open already is refused
  ("project already open: … (switchProject)").
- `switchProject {project}` parks the active project and makes the named
  one active (interface mix and audio rate follow). `listProjects` lists
  them (`dir`, `name`, `active`, `node`), read-only.
- **Address a parked project**: every command takes `project` (dir or
  folder name; a name that two open projects share needs the full path).
  `executeOp` hands it to `runInProject`: it flushes the autosave of the
  active project, swaps the slot into the context (`ctx.addressDepth`
  counts the depth), runs the command through `executeOp` (guards, node
  actions, auto-branch, undo as usual), saves the edit at once when it
  changed something, and swaps back. The reply carries `project`. Ops
  that need the transport or a device or keep running after the command
  (`activeOnlyOps`: play, record, monitor, armTrack, pluginWindow,
  automationRecord, matchSound, tuneSound, levels, position …) answer
  "project not active: <dir> (<op> runs only in the active project,
  switchProject first)" — also inside a `batch` for a parked project.
- While a parked project is swapped in, a nested message loop (waiting for
  warp files, loading presets) may run other messages: API commands wait
  until the swap is back (`callWhenSwappedBack`), the timers (autosave,
  play stop, interface, automation pass) skip a round.
- `treeClose` closes the active project, and the one parked last becomes
  active (`active` in the reply); `treeClose {project}` closes a parked
  one (saved first). `newEdit` is refused while other projects are open
  (it would replace the one that becomes active).
- The session file (crash protection) remembers only the active project.
- Flow UI: the dialog "Open project folder" lists the open projects on
  top ("Open projects": click switches, x closes a parked one, a click on
  the active one browses its folder); opening a
  song or a test project keeps the running one open (`keepOpen`), and a
  song that is open already is switched to.
- Test: `multiple_projects_flow`; test project and guide
  `multiple-projects`.
- The dialog browses a song folder on a click like any other folder (its
  subfolders show, "+ New folder" works there); a double click or "Open
  this song" opens the song. Test: `song_folders_flow`; test project and
  guide `song-folders`.

## Conventions (API contract)

- Guard messages are part of the API: `no edit`, `no tree`,
  `no tree / no edit`, `no tree open`, `recording in progress`.
- Every reply carries `version`; mutating ops count up before the handler,
  even if a guard aborts. Read-only ops do not count.
- The handler deletes nothing silently: check failures before side effects.
- Read ops do not build an audio graph: `state`/`listInputs` read the input
  assignments without a graph from the edit (`INPUTDEVICES`) — the graph is
  created at the first play (load state "audio graph"), recording, monitor
  and arm. Before, every `state` built the whole graph after loading and
  after releasing it when idle (agent project: 1.1–1.4 s).
- `state` and `treeState` are the read views; the UI polls only `position`
  (~8 Hz when playing, otherwise ~2 Hz; one request in flight per poll, pause
  during a long command), `levels` (~10 Hz when playing — level per track and
  Main through LevelMeasurer clients; `executeOp` unregisters them before
  every mutation, because the measurer holds raw pointers; plus `lufs` at the
  Main output through `LiveLoudness` — global output processor of the
  DeviceManager, sees the finished device output only in the audio callback,
  never in the render, measures the pair of the default output with the
  `LoudnessMeter` of the engine (without lock and allocation), computes only
  while it is polled; the master is at 0 dB (`unityMasterVolume` in
  `ensureRouting`, decision `docs/decisions/2026-10-26-master-0db.md`), so
  live matches `analyze`) and `inputLevel` (~7 Hz, audio node display: active
  system input through `wpctl`, otherwise empty — and wave input level).
- Live analyzer (`source/LiveAnalyzer.{h,cpp}`, op `liveAnalyzer {source}`
  in `ops/View.cpp`): the components Spectrum, Goniometer and Loudness of the
  Flow UI poll it ~10 Hz while playing, one call per source (`main` or a
  track name). The audio thread only copies samples into a ring of 8192
  frames (atomics) and feeds a `LoudnessMeter`; the message thread computes
  on every poll from the last 4096 frames: spectrum in 1/6 octaves from
  20 Hz (Hann, power mean of both sides, peak per band in dBFS — a sine
  reads its level), 256 goniometer points `[l, r]`, correlation, peak.
  Main: the ring of `LiveLoudness` (device output). Track: a `LiveScope` hangs
  as `AudioTap` on the `LevelMeasurer` of the level meter at the end of the
  chain (after the fader; MIDI track: its fader track) — engine patch
  `tracktion-level-measurer-audio-tap`, no plugin in the edit. Taps follow
  the rule of the level clients: `clearMeters` detaches them before every
  mutation, the next poll attaches again; a source nobody polls computes
  nothing and goes away after 6 s. Integrated LUFS starts over with play
  and record (`restartLiveLoudness`). Read-only, not logged, `live: false`
  without a device. The loudness history over time lives in the browser.

## Test projects

Every feature with a manual check ships a test project: a song that
already holds the material and effects the feature needs, opened in one
step (decision
[2026-12-04-testprojekt-und-gefuehrter-test-je-feature](docs/decisions/2026-12-04-testprojekt-und-gefuehrter-test-je-feature.md)).

- Definition: `dawd/test-projects/<name>.json` (bundled resource like
  `kits`, `resourceDir ("test-projects")`; name `[a-z0-9-]`) with `title`,
  `description` (English, shown to the user), `commands` (op list) and
  optional `openAutomation` (track names whose automation lane the UI
  opens).
- `openTestProject {name, dir?, keepOpen?}` closes the open song
  (`treeClosed` in the reply; `keepOpen: true` keeps it open, parked —
  section "Several open projects"), seeds a fresh folder and runs the commands one by one through
  `executeOp` — guards, node actions and auto-branch apply as for an agent.
  A folder that already holds a tree is refused before anything closes; a
  failing command closes the half-built project and names step and op.
  The build leaves no undo steps (`clearsUndo`). A string parameter that
  starts with `$DIR` gets the folder of the copy: a test project can open
  a second song next to it (`treeSeed {dir: "$DIR-b", keepOpen: true}`,
  example `multiple-projects.json`); both are deleted with the folder. Default folder: a new copy
  per open, `<config>/test-projects/<name>/<name>-<date-time>`, so an
  earlier try stays. `listTestProjects` is read-only.
- Material comes from ops, not from files: MIDI through a built-in
  instrument, audio as `bounceNode` of that node (the bounce node is the
  song the user tests, its parent keeps the source). So the repo carries
  no audio and no extra license chain.
- After the rollout of a feature `tools/test_project_cleanup.sh <name>`
  deletes `<config>/test-projects/<name>/` (closes an open copy first in
  the instance on `UNIDAW_PORT`, default 7400); the definition stays.
  `<config>` is found like unidaw does (`UNIDAW_CONFIG`, otherwise
  `~/.config/unidaw` or the older `~/.config/dawd`); `--dir <name>` only
  prints the folder, for the check `test ! -e` after the cleanup.
- Flow UI: dialog "Open project folder", entries with the tag "test
  project" in the start folder below the recent songs.
- Test: `test_project_flow` opens every definition and checks the
  automation recording project, the bent automation ramps project
  (`automation-bezier`) and the release acceptance project
  (`release-acceptance`: one small song for the whole release — two audio
  and three MIDI tracks, effects, a reverb bus with sends, two curves, and
  a guide through the features of the release, among them the audio
  editor on Pad and the Main fader in the Mixer) in detail.
- A test project with a guide (`testProject` in `guides/<name>.json`)
  starts it when it opens (`guide` in the reply; section "Guided steps").

## Guided steps

The Flow UI walks the user through a feature step by step: it highlights
the control to use next, says what to do and what to expect, and moves on
once the step is done (decision
[2026-12-04-testprojekt-und-gefuehrter-test-je-feature](docs/decisions/2026-12-04-testprojekt-und-gefuehrter-test-je-feature.md)).
For testing a feature, for learning (tutorial), and for agents that show
a workflow.

- Definition: `dawd/guides/<name>.json` (bundled resource like
  `test-projects`, `resourceDir ("guides")`; name `[a-z0-9-]`) with
  `title`, `description` (English, user-facing), `group` (heading in the
  Guides dialog: Edit and mix, Analyze, Agent, Controllers and sync,
  Layout and views — the order is `guideGroups` in `doGuides`; the dialog has a
  filter field), optional `testProject`
  (name of a test project), `steps` and optional `finish` (text after the
  last step). A step: `target` (CSS selector of the control in
  `ui/flow.html`, optional), `text` (what to do), `expect` (what happens,
  optional), `done` (optional):
  - `{ "op": "trackMix", "params": { "track": "Chords" }, "has": ["volumeDb"] }`
    — that op ran successfully with these values (exact; `track` by name
    or index; `from`, `to`, `plugin` by id or name — track name, module
    label or plugin name, group name — since the UI sends ids like `t0`,
    `p3` and an agent's guide names them) and these keys present
    (`"points[].bend"`: some element of the array `points` has the key
    `bend`);
  - `{ "state": { "playing": false } }` — the session is in that state
    (`playing`, `automationRecord`, `midiLearning` — waiting for a
    controller CC, section MIDI-Learn);
  - no `done` — the user moves on with "Next" (`guideNext`), for steps
    that only look.

  `open` (optional): `[{ "target", "text" }]` — how to reach a target
  that sits in a closed panel (automation lane, popover, dock tab),
  outermost first. Opening a panel is no op, so it is no step of its
  own: while the target is hidden, the UI highlights the last entry whose
  target is visible and not `on` (an A button or dock tab that is on has
  its panel open already) and shows its text in the box (e.g. "The automation
  lane of Chords is closed: click the A button …"), and looks again every
  300 ms until the target shows. Every step whose target sits in an
  automation lane names the A button (`.ltrow[data-name="Chords"]
  .autobtn`), one in the Routing tab the tab
  (`.docktab[data-tab="routing"]`); a lane is open after `openTestProject` only in the UI that
  opened it, not after a reload or when an agent opened the project.

  `device` (optional): `{ "model": "push2", "controls": ["device", "enc2"] }`
  — the step is done on a hardware controller: the guide box shows the
  controller from above with these controls lit (pulsing, accent colour)
  and names them below ("On Push 2: Device, then Encoder 2"); the box is
  wider while it shows. The picture is an own SVG drawing in `flow.html`
  (`#guideDevice`), positions after the public figure "MIDI Mapping" of
  the Push 2 MIDI and Display Interface Manual; every control carries
  `data-ctl` (its id) and `data-label` (its name): `enc1`..`enc8`,
  `enc-tempo`, `enc-swing`, `enc-master`, `upper1`..`upper8` (buttons
  above the display), `lower1`..`lower8` (under it), `display`, `pads`,
  `touch-strip`, `scene1`..`scene8` (1/32t at the top to 1/4), `play`,
  `record`, `undo`, `delete`, `device`, `mix`, `browse`, `clip`,
  `add-device`, `add-track`, `master`, `setup`, `user`, `mute`, `solo`,
  `stop`, `tap-tempo`, `metronome`, `convert`, `double-loop`,
  `quantize`, `duplicate`, `new`, `fixed-length`, `automate`, `repeat`,
  `accent`, `scale`, `layout`, `note`, `session`, `shift`, `select`,
  `up`, `down`, `left`, `right`, `octave-up`, `octave-down`,
  `page-left`, `page-right`. Only `push2` so far.
  `place` (optional, with `track` / `plugin` / `from` when the place needs one): a named
  place of the Flow UI instead of `target`/`open` — so an agent that
  answers "where is …" in the chat shows it without guessing a selector.
  The places live in `ui/flow.html` as the JSON block
  `<script type="application/json" id="guidePlaces">`, next to the
  controls they name: `name`, `title`, `component` (id in `COMPONENTS`;
  none = the bar at the top), `target`, optional `open` (the steps inside
  the panel, e.g. Complex for the matrix); `{track}` in a selector becomes
  the track name as a CSS string, in a text the name as it is; `{plugin}`
  likewise the name of a module as the UI shows it (label or plugin name),
  `{from}` a track or module, the row of a matrix cell (a sidechain key is
  audio: for a MIDI track its instrument) — both not checked, an earlier
  step may add the module. Optional `done` of the place:
  the op its click runs (`track-add-plugin`: `setChain` of the track,
  `sidechain-cell`: `connect` with `sidechain`). `guideStart` fills
  `target`, `open` and `done` (unless the step has its own) and
  `component` from it (`resolvePlaces`, `ops/Guides.cpp`): unknown place,
  missing track, plugin or from and an unknown track are refused.
  `guidePlaces` lists `name`, `title`, `component` and `track` / `plugin` /
  `from: true`
  (read-only). A new panel with something to show gets entries there; a
  place names one click — the matrix cell (`.rcell[data-from-name]
  [data-to-name]`), not the matrix.
  `choose` (optional): the entry to pick when the target is a list (a
  `<select>`, e.g. the plugin list behind a chain's +): the UI puts a
  marked copy of it on top of the list (`guideMarkChoice`; optgroup
  "Guide: pick this") — a native list cannot light up an entry inside
  it — and loads an empty plugin list first.
- State in the daemon, not in the UI: `ctx.guide` and `ctx.guideStep`
  (session, not in the project, not logged as a change — the guide ops
  are read-only and leave `version` alone). `executeOp` calls
  `guideAfterOp` after every op: if the current step is done, the step
  moves on and the reply carries `guide`; state steps that already hold
  are skipped at once (latch still on from an earlier try). Since every
  click of the UI is an op, it does not matter who does the step — the
  user, an agent or OSC. `position` (polled by the UI) always carries
  `guide` while one runs, so a transport that stops by itself or a guide
  an agent starts shows up without a click.
- `guide` (reply): `name`, `title`, `step` (0-based), `total`, `done`, and
  for the current step `target`, `text`, `expect`, `open`, `device`, `component`, `choose`, `manual` (no `done`);
  after the last step `text` = `finish`. `guideState` adds `steps`: text
  and status per step — `done` (op or state, or "Next" on a look-only
  step), `skipped` ("Skip" on a step with `done`), `current`, `open`
  (`ctx.guideStatus`). After `guideStop` (the user closed the box)
  `guideState` reports the last guide as `ended` until the next start —
  so an agent that shows a workflow sees how far the user got.
- Ops: `listGuides` (read-only list with `testProject` and number of
  steps), `guidePlaces` (places by name, see above), `guideStart {name}` or `{title?, steps, finish?}` (an agent's
  own guide, checked like a file and its `#id` targets against
  `flow.html` (`id="x"` or `.id = 'x'`; `ctx.uiFile`, `--ui`), its `device`
  controls against `data-ctl="x"` there — an agent cannot see the page; a
  running guide is replaced, a refused one leaves it running),
  `guideNext` (next step by hand, also to skip), `guideStop`,
  `guideState`. `openTestProject` starts the guide whose `testProject`
  names it.
- Flow UI: book button in the header → dialog "Guides" (a guide with a
  test project builds a fresh copy first); box at the bottom right with
  step, text, "Expect: …", "Skip"/"Next"/"Finish" and "Stop guide";
  the target gets the class `guideHi` (pulsing outline), re-applied after
  every re-render (`applyNodeUi`) and position poll; `#guideShade` greys
  out the rest of the page (a hole over the target whose shadow covers the
  page, `pointer-events: none`, placed every frame while a target is
  visible); visible means the target has a box on the page
  (`getClientRects`, not `offsetParent` — SVG elements like the bend
  handle have none); a target that is not visible lights up its `open` entry
  instead, or — without one — gets a general hint in the box and no
  shade. The panel of the target (`component` of the step, else the
  component whose root holds it) counts as the outermost `open` entry:
  while it is not shown, its tab (`.docktab[data-tab]`, also when its
  area is folded) lights up with "Click the tab …"; a panel the view does
  not hold, or one folded away without a tab, gets that sentence in the box
  and a button "Show <panel>" (`#guideShowBtn`, `showComponent` — comes in
  as a tab); one in a pop-out window names that window. A selector that is no valid CSS counts as not visible.
  The box moves out of the way of the lit control (`guideBoxAside`: bottom
  right, else bottom left, top right, top left — the first corner that
  leaves it free) and lies above popovers; a popover, card or floating
  panel the user left open over the lit control is named in the box
  (`#guideCovered`, `guideCoveredBy`). A popover too tall for the space
  above and below its control stays below it and scrolls (`popPlace`), so
  it never covers the button that opened it. On the phone a panel in the
  part before / after the main column is a drawer: the box says so and
  "Show <panel>" opens it (`showComponent`, `drawerOf`); the next step
  closes a drawer its target is not in. A way there through a top bar
  button folded into ⋯ lights ⋯, then its entry. A step's target out of
  view after a redraw (the Mixer scrolls back) is scrolled in again. A
  control in the head of an area (× of a tab) belongs to the area's panel.
  A list of selectors (`a, b`)
  is fine: the ± of a narrow clip sits beside it,
  `.clip[data-name="x"] .cprops, .clip[data-name="x"].sel + .clbtns .cprops`;
  menu entries are addressed inside their menu (`#layoutMenu
  [data-view="mix"]` — the View button carries `data-view` too). Track
  rows and automation lanes carry
  `data-name` (track name) as a stable address:
  `.autorow[data-name="Chords"] input[type=range]` is the fader in the
  lane. Routing (Simple): chain rows `.chain[data-name="Chords"]` (track
  or group name) with "+ send" `.sendsel` and send chips `.csend`, bus
  rows `.chain[data-bus][data-name="Reverb"]` with `.cmain` (route to
  Main), "+ Add plugin…" `#addPluginSel`.
- Test: `guide_flow` checks every bundled guide (valid, test project
  exists, `#id` targets — also those in `open` — are in `flow.html`, a
  step in an automation lane or the Routing tab names the control that
  opens it in `open`), the error texts, the
  automation recording guide step by step through the API, and an agent
  that sends "Reverb as a send" (`guides/reverb-send.json`) with names
  while the ops carry ids — status per step, skip, `ended`, the reverb
  tail in the render; `automation_bezier_flow` walks the guide of
  `automation-bezier`. `guide_device_flow`: every `device` control of the
  bundled guides is on the picture, both Push 2 guides use it, the reply
  carries it, error texts; in headless Chromium the picture shows with the
  controls lit and the caption, a step without `device` hides it.
  `guides_all_flow` walks every bundled guide and every place in headless
  Chromium (`tests/guides_all_check.js`) at 1366 x 768 and phone size: the
  test project opens, per step the lit opener is clicked like a user would
  (tab, A button, ± of a clip, menu, "Show <panel>"; double-click when the
  box says so) until the target is lit; the lit element must be the
  target, inside the window, not covered at its centre (or the box names
  the popover over it), the first match of the selector shown. Steps then
  skip on with `guideNext`; `GUIDE_WALK` in `run_tests.py` does what a step
  leaves for later ones (an op, a click, UI code) and names the few steps
  only an agent turn, another window or the MIDI loopback can show. Places run in the test
  project agent-highlight, on the desktop also with the panel closed by
  the view and in a pop-out window. A new guide or place needs no new test
  — only a `GUIDE_WALK` entry when a later step needs what it does.
  `UNIDAW_GUIDE_SHOTS=<dir>` keeps a screenshot of every failing step.

## Building a new feature

**New op:**
1. Write the handler in `source/ops/<family>.cpp`.
2. Add the signature in `source/ops/Ops.h`.
3. Entry in the table in `source/OpRegistry.cpp` (family, mutating, guards).
   If the op calls `recordNodeAction`, it belongs with its kind in
   `actionKindOf` (otherwise auto-branch does not apply).
4. Test in `tests/run_tests.py`; `bash tests/run.sh` before the commit.
5. `listOps` shows the op automatically; add one line to the MCP description
   in `mcp/unidaw_mcp.py`.

**New action type (kind):**
The kinds are fixed: collect | select | process. New behavior within a kind:
1. Call `recordNodeAction(ctx, kind, op, params, file)` in the matching op
   and enter the op with this kind in `actionKindOf`.
2. Control in `ui/flow.html` (always visible, no mode); visibilities only in
   `applyNodeUi()`.
3. Test: check the action on the node (`treeState`).

## Tools

- `mcp/unidaw_mcp.py` — MCP server (stdio): `unidaw_start`,
  `unidaw_command`, `unidaw_ops` (looks up the reference in the
  description of `unidaw_command`, without unidaw: `{op}` gives its entry
  and every sentence that names it, `{query}` the passages with the most
  of the words, shortest first, none = all op names; at most 12 000
  characters per answer).
- `tools/test_project_cleanup.sh <name>` — deletes the generated copies
  of a test project (section "Test projects").
- `tests/run.sh` — builds and runs the custom feature suite through the
  command API (own instance on port 7411 or the next free base port 7441,
  7471 …, temporary projects). MIDI recording runs headless through the ALSA
  loopback (client 14:0); the tests on it run one at a time across all
  parallel suites (`/tmp/unidaw-midi.lock`).
- Build: `cmake --build dawd/build -j$(nproc)`; start:
  `unidaw --port 7400 --log events.jsonl` (working folder `dawd/run`);
  `--interface-sim` replaces the real audio interface with the simulation
  and opens no real MIDI port, only the Midi Through loopback (the suite
  never holds the driver of the interface);
  `--window-sim` the plugin windows (no window on the screen);
  `--no-audio` opens no audio/MIDI device at all (only offline render and
  analysis). At start the engine still counts MIDI (`/dev/snd/seq`) and
  cards; so `tools/profile_plugin.py` starts unidaw additionally under
  `bwrap --tmpfs /dev/snd` and does not occupy the Fireface.
- `tools/measure_effect.py` — measures an audio effect with test signals
  (sine in level steps, tones at 100 Hz / 1 kHz / 5 kHz, IMD SMPTE and
  CCIF, a level step, an impulse, white noise at two levels, a generated
  music clip): level curve, harmonics per level and frequency, aliasing
  rest, small- and large-signal frequency response, attack/release,
  transfer curve. A plan (JSON) lists the settings (base, one parameter in
  steps, grids for interactions); every value is measured against a
  render without the plugin. `compare` checks two measurements setting by
  setting against proposed thresholds (exit 1 on a fail) — so a rebuilt
  effect is measured with the same tool as the one it is compared with.
  Starts its own unidaw like `profile_plugin.py` or uses `--port`. Before
  `addPlugin` it waits until `listPlugins` reports no `scanPending` (at most
  180 s): a file that loads slower than 10 s is scanned in the background
  and is unknown until then — Windows plugins through Wine and yabridge
  often take 20–60 s on a busy machine. `bwrap` is not the cause: the same
  "unknown plugin" came without it under load. A plugin still missing
  gets its `scanErrors`/`scanPending` entry in the error. Wine plugins:
  set `WINEPREFIX` for the call, the own instance inherits it. Test:
  `measure_effect_flow`.
- `dawd/patches/` — own fixes to engine/JUCE (submodule), until they are
  upstream; `apply.sh` applies them idempotently (CMake configure,
  `tests/run.sh`) and aborts if one no longer fits after a submodule update.
  List and upstream state are in `apply.sh`.
- Developer instance on 7400 as a systemd user service (independent of
  terminal/agent session; transient, does not survive a reboot):
  `systemd-run --user --collect --unit=unidaw-7400
  --working-directory=$PWD/dawd/run -E DISPLAY=:0 -E WAYLAND_DISPLAY=wayland-0
  -p StandardError=append:$PWD/dawd/run/unidaw.err
  -p Restart=on-failure -p RestartSec=1
  $PWD/dawd/build/unidaw_artefacts/Release/unidaw --port 7400 --log events.jsonl
  --session session.json`.
- Restart after a build (new ops need the new binary, UI changes only a
  browser reload): check `state` (no recording), then
  `systemctl --user restart unidaw-7400` — SIGTERM writes the autosave, the
  start opens the project again through the session file.

## References

- `decision.2026-10-09-agent-first-daw-eigenbau-frontend-auf-tracktion-engine-mit-befehls-api-und-event-log`
- `decision.2026-10-11-song-baum-fuer-dawd-seed-pfad-favoriten-teilbaum-terminierung`
- `decision.2026-10-13-dawd-op-registry-und-node-aktionen-als-fundament-fur-die-vier-aktions-typen`
- `decision.2026-10-11-dawd-ist-eigenstaendige-daw-flow-tree-als-strukturschicht-linearer-track-view-geplant`
- `docs/agent-ux-vorbilder.md` — MCP interfaces of other DAWs as models
  (reaper-mcp, ableton-mcp, LivePilot) and the lessons from them
- `docs/engine-bewertung.md` — evaluation of the Tracktion Engine (decision
  to keep and extend it, measurements from `bench/engine/`, engine quirks
  that unidaw works around, license)
- `docs/decisions/` — all decisions since 2026-10-24 (list and older
  decisions in `README.md`)

(the `decision.*` entries up to 2026-10-23 were outside the repo, list in
`docs/decisions/README.md`; the `docs/` files are in the repo)
