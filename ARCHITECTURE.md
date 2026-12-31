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
   `POST /upload?name=`, `GET /progress`. The server thread accepts the
   connections and reads them with one `poll` over all open ones, so a
   connection that sends nothing (Chromium opens spare ones) holds no
   other request; one without a byte for 10 s is dropped. It puts
   commands, in the order their requests are complete, into the queue of the MessageManager thread with
   `callAsync` (the Tracktion layer is not thread-safe). Some commands wait
   there in a nested message loop (`loadPreset` up to 1 s for the values of
   the plugin, `bounceNode` for its render). A command that changes the song
   and arrives meanwhile is held until the running one is done, in arrival
   order (`runCommandWhenFree`, `ctx.songOpDepth`); before, it ran in the
   middle of it, and the undo step and log entry of the first command came
   after it. Steps of the sound jobs (`matchSound`, `tuneSound`) wait too.
   Read-only commands, `play`, `stop` and `quit` do not wait, and the renders
   (`render`, `renderStems`, `renderBatch`) hold nothing. A command runs also
   when its client has closed the connection. The reply waits on
   its own thread per connection, and that thread sends it whole: the socket
   does not block, so `HttpServer::sendAll` waits with `poll` whenever the
   buffer of the kernel is full, for as long as the client keeps the
   connection open (test: `large_reply_flow`). `/audio` and `/video` answer a
   `Range` header with 206 and at most 8 MB, behind the end with 416
   (`serveFileRange`): without ranges the browser cannot seek in the file and
   starts at 0 again. `<audio>` elements take their address from `audioUrl` in
   `flow.html`, a new one each time: Chromium keeps ranges it loaded, despite
   `no-store`, and would play the old sound of a file written again. This is how `/progress`, `/health`,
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
   failing test project names this reason. If `/progress` fails twice in a
   row, the Flow UI shows the bar "unidaw does not answer" until it answers
   again, and a command without any answer says so in the status line. A 401
   means a new process with a new token: the bar then offers Reload
   (`showGone` in `flow.html`; test: `unidaw_gone_flow`).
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
     `agentStop`, `agentDismissHint`; process and stream in `source/AgentCli.*`; section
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
     ops work on the time range (section "Sections as time ranges"); also
     markers, song marks and subsections (section "Subsections")
   - `Media.cpp` — audio/MIDI: record (multi-track), insert, monitor, take,
     inputs (listInputs, assignInput, clearInput), clip edit
     (deleteClip, trimClip, moveClip)
   - `Select.cpp` — favorites on material (favoriteClip, favoriteSection)
   - `Processing.cpp` — plugin modules, routing matrix (addPlugin,
     removePlugin, connect, disconnect, routing), parameters,
     render (options: format, sample rate, bit depth, channels, range, tail,
     normalize; `channels: 1` writes mono — L and R summed at -6 dB each,
     engine patch `tracktion-mono-render-sum` (the engine alone kept only
     the left channel); the analysis render stays stereo; every offline
     render asks for stereo (`channelConfig` in `runRender`), because a
     sidechain widens the graph to four channels; `renderStems` filters through allowedClips, because the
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
     a MIDI note that already sounds at `start` extends the pre-roll to its
     start (at most 30 s), and every offline render (`runRender`) first brings
     the plugins to silence (`silencePlugins`: `reset()`, external plugins all
     notes off and silent blocks until quiet) — decision
     [2026-12-11-analysis-render-from-silence](docs/decisions/2026-12-11-analysis-render-from-silence.md);
     a render in which the engine's file cache delivered a block too late
     (silence, only its miss flag says so) runs again, at most three tries,
     then `runRender` fails (`docs/engine-bewertung.md`, 5 s timeout);
     it measures with `measureReader` — EBU R128, RMS, spectral balance in
     octave bands and in third-octave bands (`thirdBands`, from a second
     FFT over 16384 samples, because a third at 50 Hz is narrower than
     two bins of the 4096 FFT), stereo width (correlation and side/mid as
     mid/side power, overall and per band; `addStereoHints` adds a hint
     when the correlation is below 0); mono references as dual mono; `compareReference` also
     measures articulation and register of both sides through
     `voice::describeVoice` (`articulationOf`, default up to 60 s of
     comparison; longer with `articulation: true` as a job on the job
     pool — the audio of both sides is loaded on the message thread, the
     notes come on the job thread, `jobStatus` gives `progress`, then the
     articulation fields and their hints, `cancel` ends it, the answer names
     `articulationJob`; in the Flow UI the button Compare articulation in
     the result of Compare starts it, `compareArticulation`); before every render `waitForClipRenders` waits until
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
   - `Ara.cpp` — ARA 2 editor on an audio clip (family processing):
     `setClipAra` {track, name, plugin, uid? | clear} (`source/Ara.{h,cpp}`,
     section "ARA editor on a clip")
   - `PitchCorrection.cpp` — pitch correction in audio (family
     processing): `analyzePitch` {track, name | file} (read-only),
     `correctPitch` {track, name, notes, shift?, snap?, flatten?, scale?,
     reset? | clear} (`source/PitchCorrection.{h,cpp}`, section "Pitch
     correction")
   - `Repair.cpp` — repair of an audio clip from its surroundings (family
     processing): `findClicks` {track, name | file, sensitivity?}
     (read-only), `repairClip` {track, name, clicks | start, end, fLow?,
     fHigh? | remove | clear} (`source/AudioRepair.{h,cpp}`, section "Audio
     repair")
   - `Analysis.cpp` — music analysis for agents (family processing,
     read-only): `detectTempo` (tempo, beats, time signature, downbeat,
     tempo changes — section "Tempo curve of a recording"),
     `detectKey` (key, scale, chords per beat with bar/beat),
     `analyzeStructure` (sections with letter, role, bars, energy, chord
     progression and ready-made `addSection` commands for `batch`),
     `analyzeHarmony` (chroma over time, key, chords and sections for the
     Harmony view, section "Harmony view"); the
     source is a file (`start`/`end` in file seconds, without a project) or
     the mix through `renderMixRange` (from `Processing.cpp`, like
     `analyze`); over 60 s as a job, section "Long analyses". The signal processing (onsets through a third-octave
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
     level at the onset; repeated notes that basic-pitch hears as one long
     note (a low sine with a soft attack) are split where the level dips by
     6 dB (`splitRepeats`, the dips of `describeVoice`; without a grid the
     shape of the level keeps a tremolo and a beating whole); `describeVoice`
     also adds the notes of a low line that basic-pitch missed, from the dips
     and the pitch between them (`addMissedLowNotes`); no notes in the
     range = a hint with the range that sounds; `legato` (merge fragments, tie to the next onset)
     and `bends` (curve from the contour) through functions in
     `VoiceAnalysis.cpp` (`mergedFragments`, `joinLegato`,
     `onsetVelocities`, `pitchBends`); the tuning that `describeVoice` names
     (`tuneCents`) comes from the contour, up to C3 from the signal itself
     (`lowTuneCents`: the contour is off by up to 80 cents there). ONNX Runtime and models are not in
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
     `source/Separation.{h,cpp}` (four stems: SCNet XL IHF as ONNX, 11 s
     segments, 25 % overlap, linear ramps; graph and weights below) and writes only files; `jobStatus {wait}` reads
     the result — changes to the edit are made afterwards by the agent
     (addClipCommands → batch). A cache hit (`<config>/stems/…`) computes
     nothing and does not go into the pool: the job is already `done` in
     the reply (`cached: true`), even if another separation occupies the job
     thread. Since 2026-10-26 `wait` waits on the thread of the connection
     (`main.cpp` polls the state every 100 ms on the message thread), no
     longer sleeping on the message thread — jobs in steps (below, rebuilding
     a sound) would otherwise not continue.
     `cancel` ends a separation within a few seconds, also in the middle of a
     segment (`runSegment`: a second thread asks for it ten times a second and
     sets the terminate flag of ONNX Runtime, which stops at the next node) and
     while the model loads. ONNX Runtime does not stop there (mega53: about
     50 s on one core), so the model loads on a thread of its own
     (`openSession`): the job ends at once, the loading goes on, the next
     separation with this model takes it over, otherwise its memory is freed at
     the end. `quit` does not wait for it. Test: `stem_cancel_busy_flow`.
     `stems: "drumKit"` splits a drum source into kick, snare, hihat, toms
     and cymbals with `source/DrumKitSeparation.{h,cpp}` (Inverse Drum
     Machine, two small ONNX models; decision
     `docs/decisions/2026-12-25-drum-stems-inverse-drum-machine.md`): hits and
     kit profile from the mel spectrogram, one synthesized one-shot per drum,
     gains of the hits fitted to the audio, then a Wiener mask on the source
     — the parts add up to the source. Parts without sound are in `silent`
     and get no file; the cache folder carries the name of the source's
     folder, because every song's drum stem is called `drums.wav`.
     SCNet: `unidaw-fetch-models` downloads the author's checkpoint
     `scnet.ckpt` (214 MB) and unpacks the graph
     `dawd/launcher/scnet.onnx.gz` beside it as `scnet.onnx`. The graph has no
     weights: each one is an external tensor at its offset in the checkpoint
     (the LSTM weights in three pieces per matrix, because ONNX orders the
     gates differently), the Fourier tables are computed in the graph.
     `tools/build_scnet_graph.py` writes it node by node, with the channels
     last in the dual-path layers (a direct export spends a quarter of the
     time on transposes); decision
     `docs/decisions/2026-12-27-scnet-for-the-four-stems.md`.
     Also MVSep Mega 53 (BS-RoFormer, 53 instrument classes): `unidaw-fetch-models
     --mega53` (source tree: `MEGA53=1 tools/fetch_ml.sh`) downloads the
     author's checkpoint `mega53.ckpt` (1.4 GB) and unpacks the graph
     `dawd/launcher/mega53.onnx.gz` beside it as `mega53.onnx`. The graph has
     no weights: each one is an external tensor at its offset in the
     checkpoint (half precision, cast right before its use), the Fourier tables
     are computed in the graph. `tools/build_mega53_graph.py` makes it from
     an export with `tools/export_mega53.py`; decision
     `docs/decisions/2026-12-27-mega53-weights-from-the-author.md`. Load without
     graph optimization; from ONNX Runtime 1.31 this takes 7 s (1.20.1: 5.4
     min per run). `compareClasses` separates own mix and reference and
     assigns own tracks through power spectrograms (share of the class in
     the mix energy per cell, weighted by the track) — a dot product of the
     waveforms fails because of free-running oscillators.
     Measured 2026-12-25: the export gives the same as the original PyTorch
     code (difference ≤ −99 dB per class). Segments stay at 10 s, the length
     the model was trained with, although its config separates in 20 s: on two
     of our own mixes with known tracks 20 s brings the drums 0.4 and 1.8 dB
     (SDR 13.5 and 13.9 dB with 10 s) and the bass 4.6 and 2.7 dB, on a
     released song the main classes stay within 0.3 dB in level — but ONNX
     Runtime needs more than 18 GB for it instead of 9.7 GB. The drums come
     out about 1 dB too quiet in these mixes; `lead-vocal` is 4 to 6 dB louder
     than its part of `vocal` on the released song (also in the original):
     take the level of the voice from `vocal`.
     `stems: 6` (button ⧈6 on an audio clip) gives six stems of
     a song from these classes: drums, bass, vocals, guitar, keys, other
     (`separation::separateSong`, decisions
     `docs/decisions/2026-12-26-six-stems-with-mega53.md` and
     `docs/decisions/2026-12-27-six-stems-only-with-mega53.md`). Drums is per time
     and frequency the loudest of drums/kick/snare/hh/toms, keys holds piano,
     electric piano and organ, other is the rest of the source — the six add
     up to it. Silent ones are in `silent` without a file, at most 60 s.
     `describeLayers` (Voice.cpp) describes guitar, keys and other of these
     six stems, `compareSeparated` puts an export and the reference through
     them. Both are jobs on the job thread (separation and analysis,
     `startLayerJob`): the arguments, the range (60 s) and the model are
     checked before the job, the stems are cached under
     `<config>/stems/<file range> 6 mega53/` like those of `separateStems`.
     other is what the five instruments leave over: more than 14 dB below the
     loudest layer it does not count as a layer, from 8 dB below a hint says
     that it may be bleed. Its level
     can hold parts of the guitar and keys; for the balance of instruments use
     `compareClasses`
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
     The mode melodic (default) runs Rubber Band R3 with the short window
     (patch `tracktion-rubberband-r3-melodic.patch`): in tune, where R2 put
     tones up to 60 cents off. The mode percussive stays on R2, which keeps
     the attack of drums best but not the tuning (decision
     `docs/decisions/2026-12-30-melodic-stretch-runs-r3.md`). This path shifts formants with the pitch (no formant option); pitch
     correction of notes in audio uses Rubber Band R3 directly with
     formants preserved and an own pitch tracker (decision
     `docs/decisions/2026-12-11-pitch-correction-approach.md`).
     `followTempo: true` ties a clip to the tempo of the song, `followTempo:
     false` or a `ratio` ends that: the clip gets the speed back that it had
     before, or the ratio. In every direction it keeps covering the same
     seconds of the file, also when trimmed (`clipSourceTime`); switched off it
     ends at the end of the file at the latest
   - Tempo of a clip for `stretchClip {followTempo}` and `warpClip {detect}`:
     `analysis::detectClipTempo`. `detectTempo` needs 4 s; a shorter file (2
     bars from 121 BPM on) is heard as a loop, repeated to over 12 s, and
     counts only with hits on a grid of 16ths or triplets, a clear pulse and a
     whole number of beats in bars of 4 or 3 — the tempo is then exactly beats / length.
     Otherwise the error names `sourceBpm`, in the Flow UI the field Source BPM
     in the Clip settings
   - Half tempo in `warpClip {detect}`: a fast loop (170 BPM and more) is often
     heard at half its tempo with the snare as first beat. A clip that starts
     half a beat before its first beat gets markers on the beats of the double
     tempo (only when heard below 100 BPM). A tempo the clip has already (Follow
     tempo, Source BPM) or `sourceBpm` picks double or half of what is heard;
     `sourceBpm` also turns the automatic doubling off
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
     for `clipPeaks`. No `stretchClip`, no `trimClip` before the start of
     the file as long as markers are set. Reverse (`setClip reverse`,
     2026-12-18) mirrors the markers into the reversed copy the engine
     plays (`mirroredWarp`, Media.cpp: source s → L − s, warp w → M − w with
     M = L − s_last + w_last, so the first marker again has source = warp;
     the offset puts the material of the old clip end at the clip start) —
     the clip plays the same warped material backwards. On a reversed clip
     the marker sources count in the reversed audio (`warpClip`, `detect`
     mirrors the beats); a clip longer than its audio is refused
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
     Mod matrix (`setModulation`, Processing.cpp) of the 4OSC and of the
     modular synths, both behind the interface `source/ModMatrix.h`; on the
     4OSC a source
     (`lfo1`/`lfo2`, `env1`/`env2` = the mod envelopes, MPE, note,
     velocity, `cc0..127`) moves a voice parameter per note through the
     engine's `setModulationDepth`; `depth` -1..1 is the share of the
     target's range, `real` the same in the unit where the range is linear
     with a unit (Tune st). The op flushes the routes into the plugin state
     (`MODMATRIX`), so undo, presets, recipes and treeOpen carry them.
     `listParameters` reports `modulation` {sources, targets, units,
     routes}; `units` names the targets that take `real` with unit and
     span (`real` at depth 1). The module card shows them under Modulation
     and suggests an amount per target from `units` (test project and
     guide `pitch-envelope`).
     Level of a track: `faderTrackOf` (routing) returns the fader at the end
     of its own chain (after the effects, before the sum; without its own
     chain the track itself or the instrument of a MIDI track; a send after
     the last module is not a branch, it leaves after the fader —
     post-fader send, `docs/decisions/2026-10-24-post-fader-sends.md`) —
     trackMix, state (`fader`), automation and the level in `levels` use
     it. `syncFaders` moves level, pan and automation to the new place after
     every changing op and at load (mark `dawdFaderOf` on the carrier, last
     value on the track). Tracks that share an instrument share its fader
     and its mark (`t0,t4`): when one of them goes, the fader follows the
     one that stays, with curve and modifier; a track that leaves while
     others still play the instrument takes only the last value along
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
     crest at the input) with hints. Built-in transient shaper
     `source/HitShaper.{h,cpp}` (`registerHitShaperPlugin`, type
     `dawdHitShaper`; own design, no fit): `source/HitShaperDsp.h` (no engine
     or JUCE code) takes the peak over 12.5 ms (so a bass note stands still)
     of all channels and compares it with two followers — one climbs slowly
     (Attack Length), one falls slowly (250 ms). The two ratios in dB, each
     limited to 12 dB and weighted by Attack and Sustain, are the gain: no
     threshold, and a held tone passes unchanged. The gain is averaged over
     the lookahead (1.5 ms = latency), so it is in place on the first sample
     of a hit. Built-in bus compressor
     `source/Girder.{h,cpp}` (`registerGirderPlugin`, type `dawdGirder`):
     `source/GirderDsp.h` (no engine or JUCE code) takes the sample peak of
     each channel in dB, the part above the threshold times 1 - 1/ratio is
     the wanted reduction, smoothed in dB with one pole down (Catch) and one
     back (Recover). The loop aims past the wanted value by ratio - 1 times
     the distance, so a higher ratio falls faster and a way back that ends
     above zero keeps its speed until close to it. Recover Auto has a second,
     slow store: fast after short hits, late and slow after long loud parts.
     Every ratio has its own threshold; Paired gives both sides the deeper
     reduction. No colour, no latency. Two extra inputs are the key: a
     sidechain edge sets `useKey` like the trigger of the Compressor
     (`listenToKey` in `Sidechain.cpp`). Built-in preamp "Hearth"
     `source/Hearth.{h,cpp}` (`registerHearthPlugin`, type `dawdHearth`):
     maps Drive, Low, High, Output, Blend, Source and Hiss onto
     `source/HearthDsp.h` (no engine or JUCE code, shares biquads and the
     4x oversampler with `SaturatorDsp.h`): Mic bell (Source Mic), drive
     gain, coupling high pass and low bump, then 4x oversampled two stages
     (soft knee per side, `u / (1 + (|u| / knee)^sharp)^(1/sharp)` around a
     bias, small-signal gain about 1) with the Low and High shelves and the
     Output gain between them — a Low boost skips the DC of the first
     stage (low pass at `dcHz` split off before the shelf, added after it),
     Output drives the second stage, whose bias follows the level —, DC block, low pass, blend with the dry signal
     delayed by the oversampling latency (reported to the host), seeded
     hiss on top. The numbers live in `Tuning`, fitted in
     one search over all settings (`tools/fit_effect.py`). Built-in saturator
     `source/Saturator.{h,cpp}` (`registerSaturatorPlugin`, type
     `dawdSaturator`): the plugin only maps its parameters (Heat, Character,
     Hot, Tilt, Highpass, Bump, Lowpass, Lowpass Slope, Blend, Output, Level
     Match) onto the signal path in `source/SaturatorDsp.h` (no engine or
     JUCE code, so an offline harness can run it): character EQ, tilt and
     high pass before the shaper, 4x oversampled gain of a feedback loop
     (detector on the shaper output turns the gain before the shaper down
     above a knee, with its own attack, release and gain time; off per
     character when its amount is 0), a block after a loud passage (a slow
     peak follower against the peak of the current half wave: a steady tone
     never blocks, after a level drop the quiet signal is held down until
     the slow level has come down and then comes back quickly; fitted to
     short bursts; off per character when its amount is 0), input curve per side
     (slope points at levels 0.003 · 2^k, linear between them, so it stays
     monotonic; all zero = no change), soft clip per side with a
     square term before the knee (it levels off, so the clipped part turns
     symmetric again), one after it and a level follower (bias shift and sag),
     a fine correction table per side on that curve (points at distances
     0.01 · 2^(k/8) from the operating point at rest, linear between them;
     it carries notches and jumps of the harmonics over level; the detector
     of the feedback loop sees the curve without it; points beyond the level
     of the fit signals stay in line with their neighbours, so a louder input
     cannot run away; all zero = off), low pass after
     it (one table row per eighth of the Lowpass knob, interpolated between
     them: biquads relative to the setting plus a pass band gain — low
     settings also lower the pass band; Soft one section with poles and
     zeros, Steep two low passes and one such section), DC block, fixed level match per Heat, Output (wet signal only — at Blend 0 the dry signal passes unchanged). The wet path is one sample
     behind the dry one; the plugin reports the rest of the oversampling
     delay as latency. The numbers of each character sit in one table
     (`characters()`), fitted together (shaper
     numbers, input curve and correction table, on tones, sweeps
     and bursts). "Round" and "Raw" replace everything between the
     block and the low pass by two curves with a slow offset between them
     (`Character::twoStage`, null for the others): first curve (19 points
     per side) → plus an offset → second curve (36 points per side, both
     smooth between their points) → one pole high pass. The offset is the low pass and band pass output of a
     resonant low pass on the output of the first curve (it picks up the
     offset an asymmetric curve makes) plus a share of a fast level
     follower: the switching point moves with the level, a note start dips
     and swings back, and the high pass tilts the flat parts of the clipped
     wave. All numbers and both curves come from one fit on the waveforms
     of bass lines, note starts and tones per level. Built-in "Ember" `source/Ember.{h,cpp}`
     (`registerEmberPlugin`, type `dawdEmber`): maps Drive, Blend,
     Asymmetry and Hiss onto `source/EmberDsp.h` (no engine or JUCE code,
     shares biquads and the 4x oversampler with `SaturatorDsp.h`): hiss
     (seeded white noise through a one-pole low pass, per channel) before
     the drive gain, 4x oversampled curve scaled to unity small-signal gain
     — without Asymmetry a soft clip around an operating point
     (`s(v) = v / (1 + |v|^sharp)^(1/sharp)` per side at `scale · e(u) +
     offset`, `e` a square term that levels off), with Asymmetry the curve
     of a tube stage close to cutoff (softplus to a power, the other side
     limited) —, then high pass, low bell, high shelf and low pass, blend with
     the dry signal delayed by the oversampling latency (reported to the
     host). The numbers live in `Tuning`, fitted in one
     search over all settings (`tools/fit_effect.py`). Built-in "Furnace"
     `source/Furnace.{h,cpp}` (`registerFurnacePlugin`, type `dawdFurnace`):
     maps Squash, Grit and Blend onto `source/FurnaceDsp.h` (no engine or
     JUCE code, shares biquads and the 4x oversampler with
     `SaturatorDsp.h`): high pass and low pass, Squash as gain into a
     feed-forward compressor (one peak detector for all channels, soft
     knee, high ratio; the attack gets shorter with Squash; gain reduction
     deeper than a limit (about 40 dB, a little higher with Squash)
     recovers only at a slow fixed rate in dB per second, then at the
     release — the pumping after loud hits from about Squash 6 up; a loud
     hit out of quiet, found by the target rising far above a follower of
     the gain reduction, makes the reduction jump to a fixed depth that is
     held for a time that grows a little with Squash while it drifts up,
     then lets go at the release; below about Squash 6 the jump waits
     about a millisecond, so the start of the hit is only compressed as
     usual; the next few milliseconds of such a hit go deeper still,
     by how far its target lies above a fixed offset, longer with more
     Squash; a loud hit during the hold — RMS of the signal into the
     compressor above a limit, so only from about Squash 9 at 0 dBFS —
     starts it again for a longer, almost flat hold, and so does one
     shortly after the hold while the reduction is still deep), then 4x oversampled a shaper (bounded square term, soft cube)
     and Grit as gain into a clipper (`x / (1 + |x|^sharp)^(1/sharp)`
     around a bias), DC block, output gain, blend with the dry signal
     delayed by the oversampling latency (reported to the host). The
     numbers live in `Tuning`, fitted in one search over
     all settings (`tools/fit_effect.py`). Built-in "Blast Furnace"
     `source/BlastFurnace.{h,cpp}` (`registerBlastFurnacePlugin`, type
     `dawdBlastFurnace`): the same path in `source/FurnaceDsp.h` with three
     more controls — Tone (500 Hz..20 kHz, 20 kHz = off) is a biquad low
     pass after the clipper at the oversampled rate (so the slope holds up
     to the top of the band) with a level drop toward its dark end; near
     that end its corner rises again and a second biquad low pass after it
     is blended in (steep right after the corner, flatter above, where the
     rest of the first stage stays), Recovery Fast scales the release and the slow recovery rate, Blend
     mixes at equal power (sin/cos). Furnace itself renders unchanged; the
     new numbers in `Tuning` are fitted the same way. Built-in "Ripple"
     `source/Ripple.{h,cpp}` (`registerRipplePlugin`, type `dawdRipple`): a
     tremolo locked to the song. The plugin turns song time into pulses
     (Rate as a note value via the tempo sequence, so ramps count; Free =
     Speed in Hz, counted on from block to block; while the song stands the
     pattern runs on by itself) and maps the knobs onto
     `source/RippleDsp.h` (no engine or JUCE code): the gain of one pulse
     follows Shape (`Tuning::shapes`: a few points joined by half cosines
     or straight lines, Classic = the default; the pattern lags song time
     by a fixed 2.15 ms at every note value); Spread moves the right
     side ahead, then Swing makes the first pulse of each pair 0.75 to 1.25
     pulses long (2.5 ms of the lead stay unstretched), Shift moves each
     pulse by its own length (in a gap the tail of the pulse before runs
     on up to the next one; a pulse that starts early takes over at the
     last segment of the one before), Accent scales by the number of the
     pulse in its group of four. The detector (peak per control block of 32 samples at 44.1
     kHz, both sides together, before Level; opens above Threshold as Level
     or Gate up to 1, then Rise and Fall) scales depth (Depth Follow) and
     rate (Rate Follow, octaves at full level; the factor moves in a
     straight line from 1 to 2^octaves as the detector opens). With Rate
     Follow the phase runs on at the new rate and slides back to `song
     position * rate factor`, folded to 8 pulses, in 2.5 s — not while the
     detector falls. Level and the pattern gain go into a clipper at full
     scale at 4x; latency = the control block plus the oversampling delay.
     The numbers sit in `Tuning`. Built-in
     "Sway" `source/Sway.{h,cpp}` (`registerSwayPlugin`, type `dawdSway`):
     an auto panner. Song time becomes pulses as in Ripple (one sweep
     cycle, step or random place per pulse of Rate; Free = Speed in Hz);
     `source/SwayDsp.h` (no engine or JUCE code) turns them into a path
     from -1 (left) to 1 (right): linear sweeps, side to side, steps with
     a half-cosine way that ends on the pulse, random places (a hash of
     the pulse number, so every render has the same ones) with a way that
     starts on the pulse. The Hit motions move per hit instead (second
     order low cut, peak with a 13 ms release, armed again 4.75 dB below
     Hit Level). Place = Center + path * Span / 2, limited to 105 degrees;
     left gain = cosine, right = sine of half the angle from hard left
     (equal power, inverted far side past 90 degrees), the sides never mix.
     The follower (as Ripple's detector) moves Center and Span in degrees
     and, with Rate Free only, the speed: the phase then runs on at the new
     speed and takes its place in the song at the next start. Clipper at
     full scale behind the pan, then Blend against the dry input at equal
     power, delayed by the same whole number of samples. Built-in
     "Prowl" `source/Prowl.{h,cpp}` (`registerProwlPlugin`, type
     `dawdProwl`): a moving resonant filter. Its three headers have no
     engine or JUCE code: `source/FilterCore.h` (filter, 2x oversampling,
     soft stages; for other filter effects too), `source/FilterMotion.h`
     (one value per control block from a wave, random values, the level or
     the hits; knows nothing of a filter) and `source/ProwlDsp.h`, which
     joins them. The filter is a chain of equal second-order sections at
     twice the sample rate. Resonance is the peak in dB: the sections share
     the first 30 dB, one takes the rest; from 112 dB its damping is below
     zero and it oscillates. The output of each section is limited inside
     its own feedback, 24 dB above full scale, which holds the oscillation.
     Every 32 samples (at 44.1 kHz) the motion gives a new value; cutoff
     (octaves), resonance and level (dB) are the knob plus value * Depth *
     amount, and the coefficients slide there within the block. Wave and
     Random read the song position as in Sway, so every render is the
     same; Rate Free runs at Speed rounded to 0.01 Hz (the shown value)
     and is 0.5254 s ahead at the song start. The control
     blocks count from the same clock (with every Rate): each starts 4
     samples after a whole block of it — where
     a square jump falls in its block decides how the filter rings after
     it, and a render from a later time meets the full song there. Path: Input, soft stage, filter, Output and level, flipped soft
     stage, clipper at full scale, Blend against the dry input at equal
     power; latency 23 samples (reported), the signal comes 23.25 samples
     late, the dry input too (a quarter sample after the reported
     latency). Built-in "Twin
     Prowl" `source/TwinProwl.{h,cpp}` (`registerTwinProwlPlugin`, type
     `dawdTwinProwl`): two moving resonant filters, in series or parallel.
     `source/TwinProwlDsp.h` (no engine or JUCE code) joins two filters per
     channel from `source/FilterCore.h` with one motion from
     `source/FilterMotion.h`. Everything up to the second filter runs in one
     2x oversampler. In series the soft stage (Color) sits between the
     filters, so filter 2 also shapes its harmonics; in parallel it gets the
     sum. Every 32 samples (at 44.1 kHz) the motion gives one value, and
     each filter takes its own amounts of it (cutoff in octaves, resonance
     and level in dB, all times Depth), so the two can move against each
     other. Shift moves both cutoffs. Rate Free as in Prowl: Speed rounded
     to 0.01 Hz, 0.5256 s ahead at the song start. Then Output, clipper at full scale and
     Blend against the dry input at equal power; latency 23 samples, wet
     and dry 23.25 like Prowl. Built-in
     "Eddy" `source/Eddy.{h,cpp}` (`registerEddyPlugin`, type `dawdEddy`): a
     phaser. `source/EddyDsp.h` (no engine or JUCE code) holds the signal
     path at twice the sample rate, with the oversampling and soft stages of
     `source/FilterCore.h` and the motion of `source/FilterMotion.h`. The
     signal is added to a copy that ran through a chain of 2 to 24 equal
     first-order all-passes; where the copy comes back upside down there is
     a notch. Center is where the chain has turned the copy by one full
     turn (Polarity Full) or half a turn (Thin). A second chain (Ring Chain,
     Ring Polarity, Ring Shift in octaves from Center) feeds the signal back
     with a gain of 1 - 10^(-Resonance/20), and the input drops by a quarter
     of the resonance; while both chains are the same, one does both jobs.
     Notches Soft takes the direct signal from before the feedback. Double
     runs two phasers in a row with half the resonance each. From about
     20 dB of resonance a quiet, fixed hiss goes into the phaser and keeps
     it ringing (left and right differ, every render is the same). Center
     Motion and Ring Motion end at 20 and 24 kHz, and Depth is a share of
     that way. Latency 23 samples. Built-in
     "Clangor" `source/Clangor.{h,cpp}` (`registerClangorPlugin`, type
     `dawdClangor`): tremolo, ring modulator and frequency shifter.
     `source/ClangorDsp.h` (no engine or JUCE code) runs at twice the sample
     rate: low cut, phase splitter (`source/FrequencyShift.h`, its own
     header for other effects: two chains of all-passes a quarter turn
     apart, and a phase counter), then one multiplier per half. It works
     like a ring of four diodes: the smaller of signal and carrier sets the
     level, Edge makes the corner hard. Morph mixes a constant into the
     carrier (AM) or the second half in (one sideband). Regen has no delay:
     a trial step gives the output of the sample, which then goes into the
     real step. Source Tone takes an oscillator (Guard = low cut that rises
     with Shift, Turn = phase between the sides); Follow and Key take the
     input or the sidechain (input pins 3 and 4, silent without one),
     through Focus and mixed with their level (Body, Hold). Radio runs the
     multiplier at four times the rate with Station as carrier, a band pass
     at the dial and a receiver (Envelope = rectifier, Sync = second
     carrier, both into a low pass and a level control). With Envelope the
     multiplier and the rectifier take the mean between two samples, not
     the value at the sample (`Ring::mean`, `rectified`), so the overtones
     of a high Station do not fold back as steady tones. Its Regen starts
     at the transmitter. A quiet, fixed receiver noise is part of it.
     Regen also brings hiss on the air (`Pink`, 3 dB per octave down, each
     side its own, `loopHiss`), so the Radio hisses without a signal: at
     Regen 60 % about -45 dBFS, at 0 % nothing. Squelch shuts both in Sync;
     it listens to the input alone, or the hiss would hold it open.
     Latency 13 samples. Built-in
     "Flank" `source/Flank.{h,cpp}` (`registerFlankPlugin`, type
     `dawdFlank`): a stereo doubler. In `source/FlankDsp.h` (no engine or
     JUCE code) left plus right go through Input, a 1 Hz high pass (no DC in
     the copies), a treble lift, an almost
     hard clipper at 4x whose knee gets wider with Input and the inverse of
     the lift (voices Rough and Close; Open clips without it; the 4x filters
     have 128 taps; the way up has its corner at 0.475 of the rate, so
     loud treble from 18 kHz reaches the clipper softer, the way down at
     0.52), a fixed tone filter (fixed in samples, it moves with the sample
     rate; its two low passes run at the 4x rate of the clipper, so there is
     no zero at the top of the band) and into one
     delay line. Two read points move through it, one faster and one slower than
     the input: that detunes the copies, the same amount up and down. At
     the end of its range a read point jumps; a correlation search (coarse
     on a smoothed line, then exact) picks the jump where the signal looks
     most alike, so a linear crossfade joins whole periods. The start
     positions are fixed, so every render is the same. The copies are late
     on purpose, the dry input is not: no latency. The numbers sit in
     `Tuning`. Built-in "Split Flank"
     `source/SplitFlank.{h,cpp}` (`registerSplitFlankPlugin`, type
     `dawdSplitFlank`): the same doubler above a split frequency.
     `source/SplitFlankDsp.h` (no engine or JUCE code) splits each channel
     at Floor (Linkwitz-Riley, 24 dB per octave). The low band passes; of
     the high band the sides (what differs between left and right) pass
     too, and the middle goes to Blend and, through the clipper (`Drive`)
     and the delay line with its two read points (`Copies`) of
     `source/FlankDsp.h`, to the copies. Reach scales the delays and the
     length of the jumps; a copy far outside its new range crosses over to
     the start of it. At Blend 0 the level is that of the input, only the
     phase turns around Floor. The tone filter of the copies is fixed in
     samples and moves with the sample rate. No latency. Built-in
     "Relay" `source/Relay.{h,cpp}` (`registerRelayPlugin`, type
     `dawdRelay`): an early digital delay. `source/RelayDsp.h` (no engine or
     JUCE code) runs at twice the sample rate, except for the memory: 16384
     values, written and read at one clock of 32 kHz * Clock / Range. A
     curve through six samples gives the value at each tick; what comes out
     is a staircase with band-limited steps, so its images are real and the
     host's rate adds none. Band filters in front and behind depend on Range
     only. A new Delay moves the read point with a time constant of 0.25 s;
     Clock and Range act at once on what is in the memory. The converter
     stage (limit, then a low pass that closes with the level) sits in front
     of the memory and once more at the output, so a loud dry signal goes
     through it too. Repeats come back through a low pass at 4.2 kHz in
     front of that stage, which holds them above 100 %. Left and right are
     the same and separate. Latency 28 samples. The numbers sit in `Tuning`,
     one fit over all settings. Built-in
     "Oxbow" `source/Oxbow.{h,cpp}` (`registerOxbowPlugin`, type
     `dawdOxbow`): two delays that work like an early digital one.
     `source/OxbowDsp.h` (no engine or JUCE code) runs at four times the
     sample rate: Drive, a converter stage (stops just below full scale and
     gets duller with the level), a steep filter, a memory written and read
     by a clock of 32 kHz, a second filter. Time is a number of samples in the
     memory and glides; Clock (1 to 2 times), Stretch (1/2 to 1/8, the
     filters follow: 13 kHz / Stretch) and Wobble change the clock, so they
     change length, pitch and treble of what is already in there. Between
     two ticks the output holds its value: the grain of the long settings.
     Routing is a 2 x 2 feedback matrix (Shared: both outputs to both
     inputs, Split: each to itself, Diffuse: a reflection, Chain: A into B,
     Crossed: A to B and B to A, Bounce: input only into A, B repeats it);
     the input is added before the converter stage, so the loop limits
     itself and can run away without harm; a second stage sits behind
     Blend. High Cut and Low Cut are one pole each in the feedback (Filter
     Loop) or also at the output. Hold stops the writing and loops the
     memory without loss. Time by note value (Sync) counts Stretch and Clock
     in; the wobble runs on song time. Latency 35 samples. Built-in
     "Skein" `source/Skein.{h,cpp}` (`registerSkeinPlugin`, type
     `dawdSkein`): flanger and comb with up to four strands that ring as a
     chord. `source/SkeinDsp.h` (no engine or JUCE code) runs at twice the
     sample rate. A strand is a delay of one period of its note, read
     between the samples with a cubic; its line and its delayed line add up.
     The ratios of a stack are fixed (`stacks`), Tune moves them all. Regen is
     a decay time: the loop gain follows from the length of the delay, so
     low and high notes ring equally long; a soft limit in the loop holds it,
     a low shelf takes out what would pile up below the root, and the level
     drops with the ring. Sweep moves the delays, Through moves one half
     against a half that stands still (Gap sets how far apart they are), Walk
     fades from strand to strand. With Wide each side also hears the delays
     moved the other way, left and right in turn. The wave runs on song time or by note
     value. Latency 15 samples. Four strands with Wide cost up to about 10 %
     of a core. Built-in
     "Encore" `source/Encore.{h,cpp}` (`registerEncorePlugin`, type
     `dawdEncore`): echo in seven machines. `source/EncoreDsp.h` (no engine
     or JUCE code) has one signal path; a machine is one record of numbers
     (`Style`): filters, level control, curve, limits, the laws of Thin and
     Dark, and how the delay wanders. Two lines in series make the odd and
     the even repeats; only the way into the first goes through the machine.
     In "Valve Loop" and "Radio" the level control and the curve sit behind
     the lines instead, so the loop stays clean. Wander and the shifts of
     Layout Spread move only the taps that are heard, not the loop; the
     wander starts the same in every render. Curve and limit run at twice the
     sample rate, the lines take its latency off the delay: no latency, the
     dry signal stays bit for bit, the shortest delay is about 1 ms (Haze 60 ms). Sync
     reads the length of the note at the place in the song, so it follows
     tempo changes; a note over 2.5 s is halved until it fits. A new time
     fades over in 10 ms, with Slide it glides there (0.5 s). Another Machine
     empties the lines. The style table is a fit per machine over all
     settings. A machine's level control can read its own output (Haze: a
     deep change comes faster than a small one), the even part of its curve
     can be high-passed (no deep difference tones), and the limit into line
     2 has its own roundness (Valve Loop: soft, so loud repeats lose a
     little and the loop above 100 % holds its body). Built-in
     "Refrain" `source/Refrain.{h,cpp}` (`registerRefrainPlugin`, type
     `dawdRefrain`): an echo. `source/RefrainDsp.h` (no engine or JUCE code)
     is one signal path for all 31 machines; a machine is one record of
     numbers in `source/RefrainStyles.h` (filters, level control, curve,
     laws of Thin, Dark and Drive, diffuser, wander), fitted over
     frequency, level and Drive together. Two delay lines in series make
     the repeats: the odd ones leave line 1, the even ones line 2, and only
     the way into line 1 runs through the machine (at twice the sample
     rate, with the oversampling of `source/FilterCore.h`). Single and Dual
     run left and right on their own and pull odd and even echoes a few ms
     apart; Bounce plays line 1 left and line 2 right; Rhythm reads up to
     15 taps from line 1 and repeats them after one bar of the song. The
     machine's outer filter sits behind the repeats, so it colours each
     echo once. What comes back is divided by the gain Drive gives a
     quiet signal (louder echoes, not longer ones) and held below
     `loopTop`, so Repeats above 100 % settles. Some machines let their
     level control hear only a share of the repeats (`keyBack`: Squeeze,
     Scatter Cloud, Worn Cassette), so the loop above 100 % keeps ringing
     loud while a single pass is squeezed as before. Three
     machines have a filter only on the way back (`loop`: Haze less around
     80 Hz, Scatter Cloud more below 300 Hz, Worn Cassette less above
     6 kHz), fitted on how fast each band grows or dies while the loop
     rings, so the right tone wins. Worn Cassette's
     filter works only on loud repeats (`loopFrom`: share v² / (1 + v²),
     v = level of the repeats over 50 ms / `loopFrom`), so its quiet echoes
     keep their sound and a ringing loop keeps its tone instead of the
     highs taking over. Haze wears its loop out (`wear`): the wear grows by
     itself with the level of the repeats and takes its share off each
     one, so above 100 % the loop rings for some seconds (6 s at 125 %,
     9 s at 110 %) and then dies; quiet tails heal faster than they wear.
     After that a new sound echoes again. A moved time glides with a time constant of 0.5 s. The
     wander starts the same way in every render. The lines make up for the
     latency of the oversampling: no latency, shortest echo 0.75 ms. Built-in
     "Guise" `source/Guise.{h,cpp}` (`registerGuisePlugin`, type
     `dawdGuise`): a pitch and formant shifter for a single voice.
     `source/GuiseDsp.h` (no engine or JUCE code) tracks the period of each
     channel on its own (difference function, 62 to 620 Hz, one estimate
     every 5.8 ms; the search runs in small parts until the next one and
     the grains sample by sample, so neither fills a small block) and lays grains of that length again at a new spacing:
     period / ratio. A grain is a flat top with cosine sides (Tukey, taper
     0.76 of a period on each side); Throat squeezes it in time (windowed
     sinc), Follow adds the pitch ratio to that, so the sound is resampled
     as a whole. Grain centres step by the period, without a search for
     peaks. Without a note (noise, too low, too high) the grains keep their
     place: the shifted path is the input. Mode Free shifts by Shift, Snap
     goes to the nearest semitone (A = 440 Hz) plus Shift, Fixed sings
     C4 plus Shift. Behind the grains: a fixed tone filter (15 taps, a lift
     around 9 kHz), Grit (two soft limits with a slow DC coupling between
     them; gain in front rises 3.3 dB per step, gain behind falls 1.6 dB),
     a low cut at 23 Hz, then Blend against the dry input, linear. The dry
     input is delayed by the latency: the look ahead of the grains (about
     70 ms) rounded up to whole 1024 samples, 3072 at 44.1 kHz — routed
     through the matrix, a module late by more than one block is made up
     for only in whole blocks. The numbers sit in
     `Tuning`, one fit over all settings. Filter
     module "Fulcrum" `source/FulcrumDsp.h` (no engine or JUCE code, a
     module of Pergola, `fulcrum_flow`): one two-pole stage with a low, a band and a high
     output, solved without a delay in its loop. Tilt goes from low pass to
     high pass, 12 dB per octave each, through the gap (low and high cancel
     each other at one frequency) or through the band (`setMiddle`). Peak
     only rings, it never sings on its own. The way of the resonance and the
     input of the first integrator limit softly. Return feeds the output back
     to the input through a low cut and a soft limit. The voice runs
     `fulcrum::Filter` at twice the sample rate: `prepare`, `reset` per new
     note on a silent voice, `control` once per block of samples (the knobs
     slide there), `process` per sample with the FM as `bend` in semitones
     (FM of d semitones from the lowest to the highest point of a wave
     -1 ... 1: `bend` = d / 2 x wave). An oscillator at full level is an input
     of 1. The numbers sit in `fulcrum::Tuning`, one fit over all settings;
     0.5 to 1.2 % of a core per voice. Built-in
     "Sheen" `source/Sheen.{h,cpp}` (`registerSheenPlugin`, type
     `dawdSheen`): a plate reverb. `source/SheenDsp.h` (no engine or JUCE
     code) has two parts behind one high pass. The head is the first quarter
     second, the same for every Fade: noise from a fixed seed, shaped per
     octave band and time step, convolved in blocks with the first block
     direct, so there is no latency. The tail is 16 delay lines with a
     Hadamard matrix, fed after 75 ms through random taps; a chain of
     shelves per line sets the loss of each octave. These shelves are
     symmetric (a step up and the same step down cancel), so no frequency in
     the loop can gain. Fade runs through a table of fade rates per band, its
     upper end is Endless: only the treble still fades. Drift moves the lines
     a little and adds treble loss. All numbers are in
     `source/SheenTuning.h`, one fit over all settings. Built-in
     "Broadsheet" `source/Broadsheet.{h,cpp}` (`registerBroadsheetPlugin`,
     type `dawdBroadsheet`): a plate reverb with five sheets.
     `source/BroadsheetDsp.h` (no engine or JUCE code) is one signal path
     for all sheets; `source/BroadsheetTuning.h` holds the numbers, a joint
     fit over sheets, fades and bands. Preamp (Stage), cuts and bells, Gap,
     then per side a head and a tail. The head is the first 250 ms: seeded
     noise shaped in 17 bands and 11 steps of time (the envelope of a band
     moves no faster than the band is wide), made at prepare (shared
     by all instances of a sample rate) and convolved without latency. The
     tail fades in from 100 ms: 16 delay lines per side with a Hadamard
     matrix, the loss per band from the fade table; its tone is a filter of
     linear phase from the spectra the head has anyway, its delay is hidden
     in those 100 ms. Fade changes only the tail. Drift moves the lines,
     Duck adds loss to them. Left and right are two separate plates; the
     noise is the same on every machine, so two renders are the same. No
     latency. Built-in "Rotunda" `source/Rotunda.{h,cpp}`
     (`registerRotundaPlugin`, type `dawdRotunda`): a room reverb with three
     shapes. `source/RotundaDsp.h` (no engine or JUCE code): Gap with Repeat
     (bass shelf and treble cut inside the loop), then the shape. Near and
     Open: a chain of all-passes (Smear; shorter in a small room, so that it
     delays nothing), direct echoes (four, in Near two more late ones) and a
     ring of eight delay lines mixed by three layers of rotations (the
     angles of Grain: Fine or Coarse). Fade sets the loss per line and per
     late echo by its length, Dull a one-pole low pass in each of them: a
     loss per second from one table over Dull and Fade for both rooms, one
     filter at most 21 dB at half the sample rate. Swell: eight all-pass stages in a
     row, in Fine with a second one nested in each, no feedback around them.
     Span scales all delays; Sway moves the lines from a fixed start phase,
     so two renders are the same. Smear and the Sway of the first echoes
     and of Swell run the same on both sides, so a mono signal keeps its
     width. Hold keeps the ring without loss and shuts
     the input. No latency. The numbers sit in `source/RotundaTuning.h`, one
     fit over all settings. Filter module "Junction" `source/JunctionDsp.h` (no engine or
     JUCE code; a module of Pergola): four kinds from two equal two-pole stages in a row —
     `low24` (low into low), `low12` (the first stage alone), `high` (high
     into high) and `band` (high into low). Only the way of the resonance
     limits (tanh, a little off centre), so without Peak the filter is
     linear at every level; near full Peak it sings on the cutoff, a small
     noise of its own starts it. One object per voice at the oversampled
     rate: `prepare`, `setKind`, `reset` per note, `control` once per block
     (cutoff, Peak, Return; it slides across the block), `process` per sample
     with the filter FM in semitones. Each stage is solved without a delay
     (Newton steps). The numbers of the sound sit in `junction::Tuning`.
     Built-in "Shard"
     `source/Shard.{h,cpp}` (`registerShardPlugin`, type `dawdShard`): an
     echo made of grains. `source/ShardDsp.h` (no engine or JUCE code) keeps
     24 s of input per side and reads it with two heads that take turns:
     each head moves at the speed of the pitch (backwards with Reverse), so
     its delay sweeps a range, and the next head fades in over Smooth. Free,
     a grain lasts Grain / |1 - speed|; synced, a grain starts on every note
     of the song grid (the plugin passes the song position in samples of
     the tempo). Heads read on a straight line between samples. Regen feeds
     the filtered grains back (turned by 45 degrees, apart or bouncing);
     Duck follows the input peaks and moves in dB. The few constants
     (`shard::Tuning`) come from one fit over all settings. Built-in "Stairwell"
     `source/Stairwell.{h,cpp}` (`registerStairwellPlugin`, type
     `dawdStairwell`): echo whose repeats climb or fall by a fixed number of
     Hz. `source/StairwellDsp.h` (no engine or JUCE code): both sides summed
     → one-pole Bass Cut and Treble Cut → two chains of six all-pass filters
     a quarter turn apart, mixed with a turning sine and cosine (single side
     band) → delay read between two samples. One loop, fed by the left side:
     Regen times `0.5 tanh (3 x)`, so the wet output is linear and only the
     way back limits; from about 67 % it sings by itself, started by a noise
     at -120 dBFS. The right side is a second tap: the same signal (Sides
     Same) or the other side band (Opposite), so its repeats stay two Steps
     behind. The delay time slides with a time constant of 0.23 s, the other
     knobs with 8 ms; note values follow the tempo. No latency. Built-in tone drive `source/ToneDrive.{h,cpp}`
     (`registerToneDrivePlugin`, type `dawdToneDrive`): the plugin maps Bass,
     Middle, Middle Freq, Treble and Push onto the signal path in
     `source/ToneDriveDsp.h` (no engine or JUCE code, for the offline
     harness): one-pole low cut, bass shelf with a broad counter peak,
     middle peak at one of six frequencies, treble shelf — all before the
     clipper, so a boost drives it — then Push as gain, a static clipper at
     8x (polynomial bend, an early gentle bend of the negative side, a soft
     limit per side, tabulated once), the positive push partly taken off
     again, a fixed air peak and top low pass. Corner, Q and gain of each
     band are tables over the knob (points in dB, linear between them, the
     gain as a share of the knob so 0 dB stays flat); all numbers sit in
     `Tuning` and were fitted together (one fit over all settings); latency = the oversampling delay, exactly
     20 samples because the way down is taken at the first 8x phase.
     Filter module "Terrace" `source/TerraceDsp.h` (no engine or JUCE code,
     a module of Pergola): low
     pass with 24 or 12 dB per octave in two tones. Four equal one-pole
     stages in a loop without a delay, 12 dB listens after the second stage;
     only the way back limits (tanh), so without Peak the filter is linear
     at every level, and the input rises with Peak against the loss of
     bass. `lively` sings on the cutoff from Peak 95 % on, `calm` never does.
     It needs a breath of noise at the input to start singing (the voice adds
     it, as in Rung). The caller computes `LowPass::coefs` once per control
     block and slides between two of them; for filter FM it asks for
     `LowPass::stage` per sample with the cutoff times `LowPass::bend`
     (semitones from the lowest to the highest point of the wave). Runs at
     the oversampled rate of the voice. The numbers of the sound sit in
     `terrace::Tuning`.
     Built-in instrument "Rung"
     `source/Rung.{h,cpp}` (`registerRungPlugin`, type `dawdRung`): the
     first two modules of a modular synth, an oscillator and a filter, as a
     playable synth with 8 voices. `source/RungDsp.h` (no engine or JUCE
     code) runs the voices at twice the sample rate; their sum goes once
     through the way down of `filter::Oversampler` (0.26 ms, not reported
     as latency). The oscillator is one ramp per period with a moving
     corner: from Wave 0 to 25 % it folds back (rising ramp to triangle),
     to 50 % it jumps up at the corner (to the falling saw), to 75 % the
     part before the corner is flat (to the square), to 100 % the corner
     moves on (to a pulse of 2 % width); jumps are smoothed over two
     samples (polyBLEP). The filter is four equal one-pole stages in a
     loop without a delay (trapezoidal rule); only the node at the input
     limits (tanh, a little off centre), so one unknown per sample is
     solved with Newton steps. It oscillates on the cutoff from Peak 80 %
     on. A second soft limit follows per voice. Wander gives every voice
     and oscillator an offset of up to 25 cents and a slow random drift of
     about 1 cent (both with the square of the knob), from a fixed seed: two
     renders are the same. The two envelopes, velocity and pedal are plain.
     The numbers of the sound sit in `rung::Tuning`.
     Modular synth engine
     `source/ModularDsp.h` (no engine or JUCE code) and
     `source/Modular.{h,cpp}`; first instrument "Trellis" (type
     `dawdTrellis`). An instrument is a `Rack`: a list of `Slot`s, each with
     a `Kind` (its knobs, inputs and the `Module` class). Every knob of
     every module is a parameter of the plugin ("Wave 1", "Ladder Cutoff").
     Cables go from any output to any input, with a level; `Patch` sorts the
     modules by the cables, starting at the last slot (Amp): what does not
     reach it is not computed. A cable that closes a loop hears the sample
     before and is limited; the voice then runs sample by sample instead of
     in blocks of 32 (about 1.5 times the CPU). Routes of the mod matrix
     move a knob by a source in the range 0..1 of the knob, per voice, every
     16 samples; the modules slide in between. A full oscillator is
     `modular::full` high on a cable. Voices: Poly, Mono (every note starts
     the envelopes), Legato (tied notes only change the pitch), last note
     first, back to the key still down; Glide is a time per interval, Always
     or only between tied notes (Overlap); Unison 1..8 voices per note with
     Detune and Spread; up to 16 notes out of 32 voices; MPE per channel.
     Cables and routes are children of the plugin state (`CABLES`, `ROUTES`;
     without `CABLES` the ones of the rack), so undo, presets, recipes and
     treeOpen carry them; the audio thread takes a new `Patch` with a try
     lock. The engine knows the place in the song: `ModularPlugin::followSong`
     gives every block its start and speed in quarter notes
     (`Synth::setSong`; the tempo track with its ramps, and a section
     always begins a new bar, also when the one before ends inside a bar:
     `songStretches` in `EngineHelpers`, renewed by `applySectionTempos`;
     stopped it runs on at the tempo of the playhead), every module reads it as
     `Context::quarters`. An LFO with a note value (Sync) computes its phase
     from that alone, also its random values (`gyre::drawAt`), so the same
     place in the song always gives the same value, in a render, after a
     jump and in every voice; Free counts from the key in Hz. Op
     `setCable`; `listParameters` reports `patch` {outputs, inputs,
     cables}; the card shows them under Cables. New module: a class from
     `Module`, a function that returns its `Kind`, a slot in a rack. New
     synth type: a rack and a subclass of `ModularPlugin` with a name,
     registered in `registerModularPlugins`
     (`docs/decisions/2026-12-26-modular-synth-engine.md`).
     Granular synth "Scree" `source/ScreeDsp.h` (type `dawdScree`, own
     design): a rack of that engine whose sound source (`GrainsModule`)
     plays a stream of up to 32 grains per voice; an oscillator, noise and
     the multimode filter stand beside it. A `Material` is what the grains
     read: four recordings computed once per process (choir, strings, glass,
     breath: five seconds on middle C, seeded, so always the same) or the
     sample of the user, brought to one loudness and kept in halved copies;
     a grain reads the copy that has nothing above the audible range left at
     its speed, so nothing aliases. Place, length and window of a grain are
     set when it starts (Position and Scan never click), its pitch moves on
     with the note. Size x Density above 20 lowers the density; the level
     goes with the square root of the grains at once. The sample is a child
     `SAMPLE` {source, start, length} of the plugin state, set by the op
     `setPluginFile` (copied into the project like a sample of the Sampler,
     at most 60 s) and shown as `sample` in `listParameters` and the card;
     the message thread reads it, the audio thread swaps it in with a try
     lock. A missing file stays silent and stands in `missingFiles` of the state while
     Source is Sample, as with the Sampler;
     the licence lock of the analysis ops knows it (`Origins.cpp`).
     Additive synth "Tracery" `source/TraceryDsp.h` (type `dawdTracery`,
     own design): a rack of that engine whose sound source is a bank of up
     to 128 sines (`PartialsModule`), with noise through the multimode
     filter beside it. Every 16 samples the knobs draw a list of levels
     (two spectra with Morph, Count, Tilt, Odd Even, Comb), brought to the
     loudness of a full saw, and a list of frequencies (Stretch as a power
     of the partial number, Scatter); Bloom, Damp and Shimmer then move the
     levels over time, and the levels slide in between. Lists are only
     computed again when their knobs move. A partial above 20 kHz (or 0.45
     of the sample rate) is silent and not computed, so nothing aliases
     and high notes cost less. `addUp` computes eight partials at once
     (GCC vectors; built for AVX2 and for plain x86-64, both give the same
     bits): a swing per block that starts anew from the sine, with FM or in
     a loop of cables the sine for every sample. Random phases and offsets
     come from the seed of the voice: two renders are the same.
     FM and phase distortion synth "Filigree" `source/FiligreeDsp.h` (type
     `dawdFiligree`, own design): a rack of that engine with four operators
     (`OperatorModule`) and no filter. An operator is a cosine read at a
     phase that its input and its own output push to and fro (Index in rad,
     Feedback), then `Map` bends the period (Shape, Bend): one knob
     for a saw, a square, a pulse or a windowed formant, each
     without offset. Level, Keys, Velocity and an envelope per operator, so
     a modulator shapes the colour over time; the cables are the algorithm.
     Two guards instead of a filter: the map gets no steeper than a quarter
     period per sample, and Index gives way when the modulation would move
     the phase faster than 0.35 periods per sample; an operator tuned above
     20 kHz is silent. All operators of a voice start at the same point, so
     a note always has the same attack; the voices of a unison start apart
     (`Context::place`).
     Drum synth "Clatter" `source/ClatterDsp.h` (type `dawdClatter`, class
     in `source/Modular.h`): a rack with `Rack::pads`, which makes it a kit.
     A `Pad` is a drum: its module, the General MIDI keys that play it and
     its choke group. A voice then plays one hit of one drum: only that
     module is computed (`Voice::heard`), its own envelopes end the voice
     (`Module::active`), note-offs and the pedal do nothing, keys without a
     drum are silent. A new hit fades the last one of the same choke group,
     or of the same key, out within some 5 ms (`Voice::choke`) and always
     starts from silence. `Rack::fixed` takes away global knobs a kit has no
     use for (voices, unison, glide …): no parameter, a fixed value. Nine
     drums of three kinds: strike (a `twine::Pair` as sine and triangle with
     a falling pitch, noise through a `junction::Filter`), clap (noise in
     bursts) and metal (three `yoke::Pair`s as six squares, or noise). Each
     goes by cable to Out (velocity, soft limit); Filter, LFO and Env wait
     for a cable or a route
     (`docs/decisions/2026-12-27-drum-synth-is-a-kit.md`).
     Wavetable synth "Marquetry" `source/MarquetryDsp.h` (type
     `dawdMarquetry`, own design): a rack of that engine with two
     `WaveModule`s in front of the multimode filter. Its eleven tables come
     from formulas, there are no files: `spectrumOf (table, t)` gives the
     512 harmonics of each of 65 places, `Library` turns them into waves
     once per process (when the first instance starts, about 25 MB),
     all as loud as a full saw, and in ten versions with 512, 256 … 1
     harmonics. The oscillator reads the richest version whose top harmonic
     folds back to above 20 kHz at twice the sample rate — so no note is
     dull and none aliases —, with a cubic through four samples and
     between two neighbouring waves (Position). Warp bends the phase:
     Pinch and Lean turn the circle into itself (smooth, so the harmonics
     fall off quickly), Sync runs up to 8 cycles with a dip at the seam;
     the version then follows the fastest place of the bent phase, as it
     follows the FM. Another table or warp slides over from the last
     sample. New table: a name, a case in `spectrumOf`; add it at the end,
     songs store the number.
     Physical modeling synth "Sinew" `source/SinewDsp.h` (type `dawdSinew`,
     own design): a rack of that engine with a Strike (a short push), a
     Breath (a steady one) and two bodies (`BodyModule`), no oscillator and
     no filter. String and tube are one digital waveguide (`Loop`): two
     delay lines from the touched place to both ends, a one-pole low pass
     as the loss (Damping), eight all-passes for stiffness (Shape); what the
     filters delay at the pitch is taken off the line, the gain makes up for
     the loss there, so pitch and Decay stay right. A bow holds
     the string and slips with little friction (`Grip::bow`), a reed closes
     with the pressure (`Grip::reed`); its place decides between cylinder and
     cone. Membrane (`Skin`) is 40 modes of a round skin with the shape
     of the Bessel functions (`Modes`), Shape spreads their ratios to those
     of a plate. Every way back is bounded: loop gain below 1, limited push,
     soft limit at the output.
     Subtractive synth "Pergola" `source/PergolaDsp.h` (type `dawdPergola`):
     a rack of that engine with every analog model there is: five
     oscillators (Trivet, Twine, Tally, Yoke, Facet), two high passes (Weir,
     Skim), five filters (Trestle, Terrace, Junction, Thistle, Fulcrum), the
     bass switch Step, two LFOs (Gyre), two envelopes and the Amp (Tide).
     Out of the box Trivet → Weir → Trestle → Step → Amp is plugged, the
     rest waits and costs nothing. The classes there only translate: knobs
     into the units of the module, `full` into its level (Trestle and
     Thistle get a fixed gain, so an open filter is within 3 dB of its
     input), times in ms (an attack until it is full, a fall until -40 dB)
     into the numbers of `tide::Envelope`. A knob is called "<module>
     <knob>". `Rack::folds` marks such a choice of modules: `patch` then
     lists the `idle` ones, and the card shows Cables and Swap on top and
     only the knobs of the modules in use (`dvFold` in `flow.html`).
     `setCable {swap, with}` puts another module in the place of one
     (`ModularPlugin::swapModule`): cables, routes and the knobs of the same
     name and range move along, what has no place is named in `note`;
     automation curves stay with their knob. Test: `pergola_flow`
     (`docs/decisions/2026-12-27-subtractive-synth-one-rack-of-models.md`).
     Filter module "Thistle" `source/ThistleDsp.h` (no engine or JUCE code,
     a module of Pergola, checked on its own by
     `thistle_flow`): `thistle::Filter` with `prepare` (twice the sample
     rate), `setCharacter`, `control {hz, peak, feedback, steps}` once per
     block and `process (x, bend)` per sample (`x` at the level of Rung's
     oscillator, `bend` in semitones for FM). A two-pole low pass whose
     resonance is a loop from the output through a tilt that follows the
     cutoff; only this loop limits, so a loud input flattens the peak and
     leaves the lows alone. No delay in the loop: one unknown per sample,
     solved with Newton steps (the loop share stays below 1, so there is
     one solution). Burr limits the halves of the wave differently (even
     harmonics) and sings from about 90 % Peak, Sting limits hard and evenly
     and sings from about 55 %. Return feeds the output back to the input
     through a low cut and a soft limit. The numbers sit in `Voicing` (curves over the
     cutoff, one set per character) and `Tuning`.
     Module "Skim" of Pergola
     `source/SkimDsp.h` (`skim::HighPass`, no engine or JUCE code, not a
     plugin of its own): a resonant high pass for one voice at twice the
     sample rate. Two one-pole stages in a loop, solved without a delay
     (one unknown per sample); the input reaches the second stage as
     through a capacitor. What comes back is limited behind the resonance
     gain (tanh), a second soft limit sits at the output. Character
     `rough`: lopsided limits (even harmonics), a third of the lows stays,
     upside down, sings from Peak 0.87 on; `lean`: even limits (odd
     harmonics), 6 dB per octave towards the lows, sings from Peak 0.56 on.
     Singing it is about 3 semitones below the cutoff. Level as in Rung (a
     full oscillator is 1 high). The numbers sit in `skim::Tuning`, one
     joint fit per character.
     Built-in clipper `source/CrestClipper.{h,cpp}`
     (`registerCrestClipperPlugin`, type `dawdCrestClipper`; own design, no
     fit): Drive as gain, then a curve that is straight up to a knee and
     bends into Ceiling (tanh; Softness 0 = hard, 100 % = bend from
     silence). In `source/CrestClipperDsp.h` only what the curve takes away
     runs through the 8x oversampling (`tonedrive::Oversampler`), the signal
     itself is just delayed — below the knee the output is the input, sample
     for sample. The down filter overshoots, so a guard (16 samples of
     lookahead) ramps the gain down around such a peak and every sample
     stays at or below Ceiling; a hard limit there would alias. Knobs glide
     over a block; latency 36 samples
     Built-in bit crusher `source/Gravel.{h,cpp}` (`registerGravelPlugin`,
     type `dawdGravel`). `source/GravelDsp.h` (no engine or JUCE code) runs
     at twice the sample rate: low pass (In Filter) → sample and hold with a
     clock of its own → steps → drive curve → low pass (Out Filter) → Low Cut.
     The edges of the clock fall between the samples: the value is read there
     (Lagrange, six points) and each edge goes out as a band-limited step, so
     only the reading folds down, not the edges. Wander gives every hold its
     own length, left and right on their own. The steps are even or bent by
     a log curve (Contour), Coarse scales them, Blur is noise in front of
     them; below -80 dBFS a gate keeps silence silent. Random values start
     the same in every render. Latency 20 samples
     High passes "Weir" `source/WeirDsp.h` (no engine or JUCE code, two
     modules of Pergola, checked on their own by
     `weir_flow`): one pole each, linear, so no oversampling is needed for
     their own sake. `weir::Sweep` with `prepare`, `set (hz, steps)` once per
     block and `process` per sample sits before the main filter, corner 5 Hz
     to 23.7 kHz; its coefficients meet the curve in the lows and at 16 kHz,
     so it sounds the same at every sample rate. `weir::Step` sits behind the
     main filter: `set (Position, steps)` with lift (lows up by 7.7 dB), open
     (10 Hz), low, mid and high (62, 127, 297 Hz). Both slide to a new
     setting within `steps`. The numbers sit in `weir::Tuning`
     Envelopes "Tide" `source/TideDsp.h` (no engine or JUCE code, a
     module of Pergola, checked on its own by
     `tide_flow`): one `tide::Envelope` per voice and envelope with `start
     (note, velocity)`, `stop`, `active` and `next (settings, seconds)` once
     per control block; the step is solved exactly, so its length does not
     matter. Three kinds: `overshoot` (straight up to 1.3, then down; release
     = decay time, or cut), `charge` (rise that slows down) and `ramp`
     (straight, optionally `rounded` or `stepped` every 2.3 ms). Falls are
     exponential and aim a little below zero, so they end. `overshoot` has
     its own course for the level of a voice (`Use::level`: saturated,
     soft notes swell late); an amplifier takes that one, every
     other target `Use::modulation`. Knobs run 0..1; rate = exponential law
     of the knob plus a leak. Velocity lowers where the envelope goes, not
     where it is, so a second note on a sounding voice does not jump. The
     numbers sit in `tide::Tuning`
   - `SoundMatch.cpp` — rebuilding a sound (family processing, section
     "Rebuilding a sound"): `matchSound`, `tuneSound` as jobs in steps on
     the message thread; measurement from `Voice.cpp` (`SoundMatch.h`)
   - `source/BandLimitedEdge.h` — the table for band-limited jumps and bends
     (header only, no engine or JUCE code), shared by the oscillators Tally,
     Trivet, Twine and Yoke, which call it `Edge`; a new oscillator uses it too
     instead of a copy
   - `source/TallyDsp.h` — oscillator "Tally" (header only, no engine or JUCE
     code; a module of Pergola): a ramp (plain or cut by gates), a pulse and a square one
     or two octaves below, all from one counter over four turns, plus noise.
     `prepare` with the oversampled rate and a seed, `setPhase` at the start
     of a note, `set` once per control block (shapes, width, levels; the
     levels slide), `next` per sample with the turns per sample, so the pitch
     may change at every sample. Edges and bends are band-limited over eight
     samples (`Edge`); the output is `Oscillator::delay` samples late. For
     the voice: `stretchCents (note)` is the tuning a few cents above the
     tempered pitch, `Tuning::widthSpread` the spread of the width per voice
   - `source/TrestleDsp.h` — ladder filter "Trestle" (header only, no engine or
     JUCE code; a module of Pergola): four equal stages in a loop solved without delay,
     24 or 12 dB per octave, each stage limits its input. `prepare` with the
     oversampled rate, `control` once per block (cutoff in Hz, Peak and
     Return 0..1), `process` per sample at the level of Rung's oscillator
     with the filter FM in semitones. Peak sings from about 85 % on, on the
     cutoff; Return feeds the output back to the input — more body, then a
     howl. Rung keeps its own ladder, so saved songs sound the same
   - `source/YokeDsp.h` — oscillator pair "Yoke" (header only, no engine or
     JUCE code; a module of Pergola): the first gives a triangle, saw, pulse with Width or
     noise, the second a saw, square, thin pulse or cross, the product of the
     first with the square of the second. `prepare` with the oversampled rate
     and a seed, `setPhases` once (both run freely between notes), `set` once
     per control block (waves, Width, two levels; the levels slide), `next`
     per sample with the turns per sample of both. Edges and bends of the
     finished mix are band-limited over eight samples (`Edge`); the output is
     `Pair::delay` samples late and twice as loud as Rung's oscillator
     (`Tuning::level`)
   - `Presets.cpp` — presets (family processing): `listPresets`,
     `loadPreset` (undoable, no node action), `savePreset`. Sources in
     `source/Presets.{h,cpp}`: unidaw presets (`<config>/presets/<Plugin>/`,
     plugin state base64 or ValueTree for built-in ones), named programs
     (for LV2 the presets sorted by URI, `juce-lv2-preset-order.patch` —
     catalogs store the number; the program that is already the current one
     loads again, `reloadCurrentProgram` — the engine skips it; Dexed 1.0
     drops program changes for up to 2 s after its state was restored, so
     its programs go through the state like a cartridge voice), Surge XT .fxp (patch from byte 60), u-he .h2p (`#pgm=` + text),
     .vstpreset (Comp/Cont chunks), DX7 cartridges for Dexed (one entry per
     voice; swap the cartridge in the state, unpack the voice itself into
     the edit buffer). Raw component states go into the XML shell of JUCE's
     host for VST3 (`VST3PluginState/IComponent`), for LV2 plugins built with
     JUCE (Surge XT) as Base64 into `<URI>:StateString` of the Turtle state —
     that sounds, but the plugin reports no values, so the answer carries a
     note. A unidaw preset of the other format is an error. After that the message
     loop runs briefly until the parameters have caught up. `sound` with a
     base also puts the knobs that a Dexed preset leaves alone (Cutoff,
     Resonance, Output, MASTER TUNE ADJ, MonoMode, OP switches) back to their
     start value (`resetKnobsOutsidePreset`, `matchSound` too), so an
     explored sound is the same after any other; name, path and program keep
     them as they are
   - `source/GyreDsp.h` — LFO "Gyre" (header only, no engine or JUCE code; a
     module of Pergola): sine, triangle, rising and falling saw, two squares and two random
     waves (a new value twice per turn, jumped to or reached in a straight
     line). `start` with every note, `next` once per control block, exact for
     any step length. Restart `song` follows the position in the song, `note`
     begins at Phase, `phrase` only with the first key (the voices share one
     LFO), `chance` anywhere. The rate moves in octaves without a limit, the
     fade takes (2.5 x knob)^3 seconds and grows with the square of the time;
     `positive` shifts the wave to 0..1 before the fade. The host turns a
     tempo into Hz and passes the song position in turns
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
     node action `applyRecipe`; one undo step for all of them, which takes
     the branch along; a failure leaves nothing behind, also without a
     branch), beats
     from the start of the target section (`section`, otherwise the one
     under the playhead), fader of the recipe with volume/pan automation
     only on new tracks; `findRecipes` (words, kind, tags, plugin; checked,
     stars, successes first), `recipeInfo`, `rateRecipe` (use/rating;
     status checked moves it into the repo); `pluginInfo` names the recipes
     of a plugin (`recipesWithPlugin`)
   - `source/TrivetDsp.h` — three oscillators and noise "Trivet" (header only,
     no engine or JUCE code; a module of Pergola): each sweeps through the waves of Rung
     (0 ramp, 1 triangle, 2 saw, 3 square, 4 thin pulse). The second and third
     can start again with every turn of the first (`sync`), and the wave of the
     first bends their pitch by up to two octaves each way (`fm`), whatever its
     own level; it arrives 2.9 ms late (`Tuning::fmLate`). White or pink noise,
     quadratic in its knob, joins the mix; a low cut at 13 Hz takes the offset.
     `prepare` with the oversampled rate and a seed, `setPhases` once (all three
     run freely between notes), `set` once per control block (waves and levels
     slide), `next` per sample with the turns per sample of all three. Edges
     and bends are band-limited over eight samples (`Edge`); the output is
     `Trio::delay` samples late. Rung keeps its own oscillators, so saved
     songs sound the same
   - `source/TwineDsp.h` — oscillator pair "Twine" (header only, no engine or
     JUCE code; a module of Pergola): the first gives triangle, saw, pulse and noise, the
     second sine, triangle, saw and pulse, any of them at once (their mean),
     each pulse with its Width. The first moves the pitch of the second (fm,
     up to four octaves each way) and restarts it (sync); Mix fades between
     them. Shape: `straight`, `warm` (the mix of each oscillator through a
     soft limit) or `chipped` (a step at the top of the triangle). `prepare`
     with the oversampled rate and a seed, `setPhases` once (both run freely
     between notes), `set` once per control block (mix and fm slide), `next`
     per sample with the turns per sample of both. Jumps and bends are
     band-limited over eight samples, after the soft limit, so `warm` does
     not alias; the output is `Pair::delay` samples late, at twice the level
     of Rung's oscillator, and carries a constant part when a pulse is off
     the middle. The numbers sit in `twine::Tuning`
   - `TrackPresets.cpp` — track presets (family recipes, see "Track
     presets"); `ChainCapture.h` — what recipes and track presets share:
     `captureChain` (modules → op steps) and `playStep`
   - `Library.cpp` — sample libraries (family media): `sampleLibraries`
     (add/remove folders, index state; in the Flow UI "Folders…" in the
     filter row of every sample search, the folder comes from the folder
     dialog: `dirOpen (pick)`), `findSamples` (search through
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
     and choke groups, attack/release and mute per sample and gain down to
     -96 dB come from the engine
     patch `dawd/patches/tracktion-sampler-layers.patch` (SOUND properties
     only if set — old projects load unchanged); `update {file}` swaps the
     file of one sample and keeps its settings (`setSoundMedia`, excerpt
     back to the whole file); samples on the same key sound together
     (a layer) unless velocity ranges or a round-robin group split them.
     `sliceSample` cuts a sample of the sampler, a file or an audio clip into
     slices, one per key: they are excerpts (start/length) of one file, not
     new files, one-shots in choke group 1, and replace the mapping. Where to
     cut is in `source/Slicing.*` (no engine): by onsets (`drums::onsets`,
     each hit confirmed by its rise in level, which the logarithmic detector
     does not see), by pitch (curve of `pitchcorr::track`, no model needed),
     or at times. The beats come from the op: a clip is cut on the beats of
     the song (`clipSourceTime`), a file at bpm or the tempo `detectTempo`
     hears. Cuts move to a zero crossing within 3 ms. A file whose licence
     forbids analysis can only be cut by beats with bpm or as a clip on the
     beats of the song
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
   - `source/FacetDsp.h` — digital oscillators "Facet" (no engine or JUCE code,
     a module of Pergola, checked on its own by
     `facet_flow`): `facet::Pair` is one voice of two oscillators with seven
     shapes (Swarm, Wrap, Noise, Echo, Pulse, Ramp, Triangle), two knobs per
     shape (Form, Twist), FM, sync and ring from 1 to 2, and Mix. Run it at
     twice the sample rate: `prepare (oversampledRate, seed)`, `reset` per
     note (a new place in the period from the seed, so renders repeat),
     `control (settings, hz, steps)` once per block, `next` per sample. The
     shapes are formulas over the phase; `clean` smooths every jump and
     corner with a table of a band-limited step and ramp, 4 samples of
     latency at the doubled rate; off, the formula is sampled as it is. Uneven
     shapes carry a constant part, so a high pass belongs behind it. About
     0.3 to 1.2 % of a core for both oscillators. The numbers sit in
     `facet::Tuning`
   - `Automation.cpp` — automation over song time (family processing):
     `listAutomatable`, `automation`, `setAutomation`, `clearAutomation`,
     recording during playback (`automationRecord`) and afterwards
     (`captureAutomation`)
   - `View.cpp` — state, transport, mix (mute/solo, volumeDb, pan)
   - `Audio.cpp` — audio settings (`audioSettings`): buffer size and the
     chosen audio interface global (`audio.json` in the `--config` folder;
     `outputDevice`/`inputDevice`, per audio API, wins at the next start if
     the device is there; under JACK the list keeps only the PipeWire
     devices from `pw-dump`, Audio/Sink and Audio/Source; `missing` names a
     chosen device that is gone or came back without links — read from the
     links in `pw-dump`, the choice itself in `chosenInput`/`chosenOutput`),
     rate and
     recording bit depth per song (`tree.json`, applied at open). Under JACK through
     `pw-metadata` `clock.force-rate`/`force-quantum` and reopening the
     device (JUCE reads rate and block only when opening); unidaw releases
     only what it set itself, everything at exit. Under ALSA only its own
     device setup (0 = start value). UI: the settings dialog at the gear
     button (`#audioBtn`, `renderAudioPop` in `flow.html`) — sections
     Audio, OSC, MIDI sync, Ableton Link, Controllers (`#setAudio`, `#setOsc`,
     `#setMidiSync`, `#setLink`, `#setControllers`) on one subgrid, each renderer
     (`renderOscRows`, `renderMidiSyncRows`, …) redraws only its own host;
     status values are labelled rows (`setStatus`).
     `midiSync {port?, mtc?, clock?, mtcFps?}` (family session): MIDI Timecode and
     MIDI Clock out at one MIDI output — engine native
     (`MidiOutputDevice` sendTimecode/sendMidiClock, generators in the
     playback graph, which builds sync nodes only for ports that send, so
     the op restarts playback). Flags per port in the engine's
     `Settings.xml` (`--config`), one port at a time; no node action, no
     undo. MTC rate `mtcFps` 24 (default), 25 or 30 non-drop (the engine
     has no 29.97 drop frame): the engine takes it from the timecode format
     of the edit, unidaw keeps it as a setting of this computer
     (`midi-sync.json` in `--config`) and puts it into every edit
     (`midiSyncApply`: at load and after every op). Plugins see the same
     rate as frame rate of the host. Engine fix:
     `tracktion-midi-timecode-full-frame-30.patch` (at 30 fps the full
     frame said drop frame, the quarter frames non-drop).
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
     when idle. Refused against `midiSync` MTC on the same port (loop),
     both ways; the Flow UI says so in the section and offers to turn the
     other direction off (`portRefused`).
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
     ALSA mixer elements of the snd-usb-audio quirk (a kernel patch)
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
   playhead, snapping to the clip grid of the zoom and to section borders, Ctrl = free; sections + bands, tracks with waveform/notes from `clipPeaks` — or, per audio track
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
   middle = last tab, on a tab row = tab at the spot of the line:
   `layoutTabDrop`; also within its own row, by keyboard Ctrl+Shift+←/→:
   `shiftTab`). `tabsPlaced` makes the new order: Routing and Mixer stay
   side by side, no other tab goes between them. The order is `tabs` of the
   area in the view. Test: `tab_order_flow` (`tests/tab_order_check.js`,
   test project and guide `tab-order`). Split handles resize down to `min` (in height the `min` of
   the open tab: an area is as tall as its open tab needs — Mixer with
   fader and value, MIDI editor with two octaves — and lower again on another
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
   name, a copy), Save as… (a title an own view has already: asks, then
   replaces it), Rename… (a taken title is refused), Delete… (Undo in the
   status line),
   Reset to saved and "Add component"; Ctrl+Shift+S saves. "In this view,
   not on screen" names the components that are in the view but not on the
   page (`awayOf`: in a hidden side, in another window, a tab past the edge
   of its area); a click shows them (`showAway`). A view keeps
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
   dropped onto the head of an area docks it there as a tab at the spot of the line, ⇲ docks it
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
   List of the shortcuts (2026-12-30): dialog `#keysDlg`, filled from the
   constant `SHORTCUTS` (groups of `[keys, what it does]`, keys and mouse
   gestures) by `openKeys`. `?` (not in a field) and F1 open and close it;
   the search has it as the command "Keyboard shortcuts" (found with
   shortcut, hotkey, help), the Guides dialog as a button in its footer.
   Esc closes only the list. A new or changed key gets its line in
   `SHORTCUTS`. Test: `shortcuts_flow` (`tests/shortcuts_check.js`).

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
(recipe drafts), `track-presets/` and the engine settings `Settings.xml` (audio device,
device type, MIDI; `DawdPropertyStorage` in `Dawd.cpp`). The test suite and
the measuring tools pass their own folders — no instance shares the engine
settings of another (a JACK trial run from another branch took the device
from everyone on 2026-10-16). unidaw finds plugins without a stored list
(folder scan at `listPlugins` and an unknown name; per plugin file the
result stays until the process ends, only new or changed files are scanned
again — the full scan held the message thread for 12–15 s).

Plugin knowledge (`dawd/plugin-profiles/`, in the repo, read at run time):
`coreset.json` (core set with category/purpose — listPlugins), profiles
`<format>-<uid>.json` (effect per parameter, `tools/profile_plugin.py`,
parameters of the same kind measured once — `sameAs` —, those that share a
name, "Model (2)", each on its own — pluginInfo/listParameters), preset catalogs `<format>-<uid>-presets.json`
(class and sound words per preset, `tools/profile_presets.py`, change
thresholds without rendering again: `--reclassify` — findPresets, search
words → class/sound word through `presetSynonyms()` in `ops/Presets.cpp`;
per preset also the CLAP vector for findPresets `text`/`like`), sound
catalogs `<format>-<uid>-sounds.json` (explored sounds: base preset +
changed parameters, features, vector — `tools/explore_sounds.py`,
findPresets with kind "sound", loadPreset `sound` — the id, or
`{base, params}` from its result when a later run displaced the sound and
its id is gone; `features.glideMs`
over the whole note step like dawd; the values describe what `loadPreset`
gives on a fresh plugin, without leftovers of the sound before —
`load_clean` in `tools/profile_presets.py`; measure a whole catalog again:
`tools/remeasure_catalog.py`; an instrument with exchangeable oscillator or
filter models has a module map in its profile — `modules`, which control acts
under which model, `tools/profile_modules.py`, switches from `coreset.json` —
the exploration only turns acting controls and now and then swaps a module,
presets and sounds name their `modules`, which findPresets searches too,
[decision](docs/decisions/2026-12-25-sound-catalog-modules.md)) and short notes
`notes/<format>-<uid>.md` (pluginInfo `notes`; every core-set plugin with a
profile has one, and every built-in core-set plugin has a note and, if it
has parameters, a profile — `plugin_info_flow` checks it, so a new built-in
effect ships with both; pitfalls from the
measurement, and what field tests showed under "Field tests:", added
between test runs, never during one). The tools start unidaw with `--no-audio` under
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
logged; of `state` and `routing` only that they ran (`result` = `{ok,
version}`), an error in full; `jobStatus {wait}` polls internally every 100 ms and logs only the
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
- **The song cannot be saved** (no write access, folder gone, disk full,
  any failed write): `notSaved` — one sentence with the reason and what helps —
  stands in `state`, `position` and the reply of every mutating op, `treeOpen`
  included, only while it is so. Missing write access is seen before the first
  change, another reason after the first failed save. The flags live in
  `TreeState` (`unsaved`, `editFailed`, `treeFailed`; not in the file), the
  text comes from `notSaved` in `Dawd.cpp`. After a failed save the timer tries
  again every 3 s, so the changes land on disk once writing works. While
  changes are not on disk, `treeClose`, `newEdit`, `openTestProject` (without
  `keepOpen`) and `treeCheckout` refuse; `treeClose {discard: true}` closes
  without them. `quit` and SIGTERM do not wait. The Flow UI shows the sentence
  in a bar above the status line, × hides it for this song. Test:
  `song_no_write_flow`.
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
  `updateSection`, `moveSection`, `addMarker`, `updateMarker`,
  `addSubsection`, `updateSubsection`, record stop,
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
  both off for their duration (`ScopedListeningOff`). Loading another
  edit of the same song (`loadNodeEdit`: branch, checkout, undo/redo,
  auto-branch, recipe, compact) takes solo and the listening mute over to
  the tracks of the same name; `treeOpen` of another song does not.
  Lane choice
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
  except warp, clip FX and pitch files (`media/<name>-warp<n>.wav` from
  `warpClip`, `media/<Clip>-fx<n>.wav` from `processClip`,
  `media/<Clip>-pitch<n>.wav` from `correctPitch`,
  `media/<Clip>-repair<n>.wav` from `repairClip`) whose name is
  then no longer in any string (the original of a processed clip,
  `DAWDFX`/`ORIGINAL`, is also a reference): remaining edit files with base
  snapshots and every other `*tracktionedit*` in the project folder,
  trimmed edits without their falling material, `tree.json`. The undo
  history does not count, `treeCompact` deletes it. Preview and run name
  every falling clip with its track (`clips: [{track, trackName, name}]`) and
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
  (`treeBranch`, label "<track>: Notes|Sound|Mix|Favorites" or "Song:
  Arrangement|Sound|Mix|Favorites", decision 2026-10-18 after field test 1d: one node
  held 24 actions over all tracks) and runs the op there; the reply carries
  `autoNode` {node, parent, kind, label}. The Flow UI puts "new node …"
  behind the op's own message in the status line (`sayHint` in `api()`,
  test `auto_node_message_flow`). If the op fails, the empty child
  node is removed again (`treeDelete`). `record` books its action only at
  the stop: a stop without a take (a MIDI take without notes) leaves the
  child node of the start without an action — it goes again with its empty
  lane (`removeEmptyAutoNode`, like `undoDelete`), the reply carries
  `removedNode` and `track: -1` (2026-12-17). A loose edit (`newEdit`) has no
  tree: `newEdit` closes an open tree first like `treeClose` (reply with
  `treeClosed`), otherwise the actions of the new song would land in the
  log of the open node (2026-11-26). `newEdit` is no way to start a song:
  a folder or a new path without a file extension is refused before
  anything changes, every reply carries a `hint` to `treeSeed {dir}`, and
  the MCP texts (`newEdit`, `treeSeed`, `unidaw_start`) say the same —
  agents asked to "start a new song in <folder>" took `newEdit` and got a
  file named like the folder without a tree (2026-12-11). Clip editing in a collect node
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
  that replaces another note reports `replaced` (field test 2/3). **A note
  closes the node:** if its note was written after its last action
  (`noteUpdated` not before the `created` of that action), the next action
  gets a child node even with the same kind and focus — an `addPlugin`
  landed in the final node that was already rendered and described
  (2026-12-18). Can be
  switched off per project: `treeSettings {autoBranch}` (in `tree.json`).
  Existing mixed nodes stay as they are.
- **Instrument in collect:** `createTrack {type: midi, instrument}` and
  `pickInstrument {track, instrument}` wire track → instrument → main and
  book a collect action — making material audible is part of bringing it
  in, not a change of kind. `preset` (as `loadPreset` takes it: `{path,
  program?}` | `{program}` | `{name}` | `{sound}`) loads that sound into the
  new instrument in the same action and undo step; one that does not load is
  an error and changes nothing. `addPlugin {name: <instrument>, track}` on a
  MIDI track without a path to main wires the same way (track →
  instrument → main or the master chain), but books a process action.
- Rules for favorite paths and termination: older decision
  `decision.2026-10-11-song-baum-fuer-dawd-seed-pfad-favoriten-teilbaum-terminierung`
  (list in `docs/decisions/README.md`).

Recording/insert conventions (they are in the decisions of 2026-10-12; the
limit to the section was replaced by
`docs/decisions/2026-10-24-sections-als-zeitbereiche.md`):

- A section is required, but it is only the starting point: the recording
  begins at its start, or at `start` (seconds) / `startBeat` counted from it,
  and runs until stop (no punch, no auto-stop). The reply names the song time
  in `start`. With the loop on the engine always records from the loop start
  (`looping: true` in the reply). The Flow UI records from the play cursor;
  selecting a section takes the cursor away, then from the section start; with
  neither from the playhead (`recordPlace`,
  [decision](docs/decisions/2026-12-30-recording-starts-at-the-playhead.md)).
  Push 2 and Mackie Control record from the start of the section under the
  playhead (test `record_from_playhead_flow`). Inserts
  keep their whole length. If a take or insert reaches past the last
  section, an auto-section is created (section "Sections as time ranges").
- With assigned inputs (`assignInput`) ONE record takes all tracks with an
  assignment at the same time (multi-track record); without an assignment
  the fallback applies (default device, one take, `type`/`track` param).
- The engine applies new targets and their arm state in an async update.
  unidaw runs it before the transport starts (`applyPendingArming`, patch
  `tracktion-record-arm-before-start`): after the start it would stop every
  take and punch it in again.
- **A take that is not written is an error** (test
  `record_many_tracks_flow`). At the start: a track without a take file gives
  `ok: false`, the new lanes go, the tracks stay armed. At the stop: an audio
  take more than 0.5 s shorter than the time played gives `ok: false` with
  `lost: [{track, laneOf, name, written, played}]`; the takes stay in the
  song. If the recording ended before `record {on: false}` (a write failed, or
  playback was stopped), `position` carries `recordingEnded: true` until
  `record {on: false}` collects the takes and replies with an error; the Flow
  UI does that by itself and shows the reason in the status line.
- Every recording becomes its own lane of the target track (track 2 → track
  2.1, 2.2 …), which runs through its routing. `addClip`/`addMidiClip` go
  into the playing (or named) lane if there is room; a new lane only for
  the first clip, for a different type or with `newLane: true` (take);
  overlap is an error that names the clip
  ([decision](docs/decisions/2026-10-29-ueberlappung-fehler.md)). An insert
  in the Flow UI passes `newLane: "overlap"` to `addClip`: over a clip it
  becomes a take on a new lane instead of the error
  ([decision](docs/decisions/2026-12-30-insert-goes-next-to-the-clips-that-play.md)).
  A clip on the track itself (bounce, seed audio) counts like one on the
  playing lane; a take over it first moves the clips of the track to a lane,
  so that they can fall silent
  ([decision](docs/decisions/2026-12-31-take-over-a-clip-on-the-track-itself.md),
  test `clip_on_track_overlap_flow`). `addClip`
  reads the file first: one it cannot read is an error and leaves no track
  or lane. The group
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
    `tracktion-flush-pending-values`) gives the proxy 32 samples from the
    message thread. Such a block waits like a heavy call (10 s instead of
    one block) and afterwards takes at once what the plugin reported in it
    (`syncFromHost`) — in-process these reports go to the listeners inside
    the block itself.
  - Editor queue: an open LV2 editor in the host queues its changes for the
    next block; the engine counts only its own editors
    (`numOpenEditors`). So before every op and every 100 ms
    (`RemoteWindow`) `markLv2EditorPending` sets `markValuesPending` — saving
    without a graph then gives that block as in-process.
  - Restart after a crash: after `setState` and `prepare` 32 samples in the
    new host, before the audio thread takes it — LV2 reports restored patch
    parameters only from a block (otherwise unidaw showed the default values
    afterwards). VST3 gets 32 such blocks, then `info` with the
    controller sync: Surge XT loads the state only in a block and renames
    its parameters from the 12th block on — without an audio device the
    names of its default patch stayed until the next render (test
    `surge_names_flow`).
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
- **Loading a new instance:** if the host dies while loading, a fresh host
  tries once more (`createSandboxed`; the yabridge bridge sometimes aborts on
  a cold Wine start). If that fails too, `addPlugin`, `pickInstrument`,
  `createTrack {instrument}` and `linkPlugin` answer `cannot load <name>:
  <reason>` and take the module away again (`loadModulePlugin`) — a module
  without an instance has no parameters.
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
  from the child's start-up line `{"i": -1}`; an LV2 bundle is scanned once,
  however many plugins it lists) — several hanging files cost about 10 s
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
  A project opened before its plugins are in the known list (first start
  with a fresh config folder, a plugin installed just now) shows them with
  `format ""` in `routing`: a render meanwhile is an error that names them,
  not a file without them, and `loadPluginsFoundLate` loads them with their
  saved state as soon as the scan knows them, in the active and the parked
  projects (before, they stayed silent until the project was opened again).
  Test: `plugin_found_late_flow`.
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
  (audio → audio). MIDI goes only into midiFx/instruments and MIDI tracks,
  audio only into audioFx, audio tracks and Main; MIDI reaches Main only
  through an instrument. No loops,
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
- **Every source on every target** (since 2026-12-11, decision
  `docs/decisions/2026-12-11-routing-matrix-every-source-every-target.md`):
  a track is a target too. The first edge into it gives the track an input
  bus (`dawdInBus`, number from `allocateBus`) and an AuxReturn at the
  start of its plugin list (`ensureTrackInput`) — the signal runs with the
  clips through its fader and chain and renders like every edge (the
  engine's "track as input device" is left out of renders, so it is not
  used). `routingState` lists the tracks as columns after Main. A frozen
  track takes no input (`trackInputError`), `freezeTrack` refuses a track
  with an input. **Inputs** (audio interface, MIDI ports) are rows
  `in:<name>`: an input device in the engine only targets tracks
  (`InputDeviceInstance::setTarget`), so they feed tracks only.
  `executeOp` turns `connect/disconnect {from: "in:<name>", to}` into
  `assignInput`/`clearInput {track, input}` (no node action, as before);
  `addInputRouting` (`EngineHelpers`) adds `inputs`, `inputMatrix` and
  `inputReasons` to `routing` and `state.routing`. Test `routing_any_flow`,
  test project `routing-any`.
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
  the key. A render of only some clips (stem, clip render, analysis of a
  track) leaves the key source silent, so `RenderRun` first renders the clips
  behind the missing keys (`modulesMissingKey`, `clipsOfKeys`),
  `dawdSidechainIn` records channels 3/4 by song time into a temp file
  (`KeyTape`), and the render itself plays them back from there: the module
  works as in the mix, the key source stays out of the file. The pre-roll of
  an analysis also reaches back to a key note that already sounds. `renderStems`
  records each key once for all stems; a track without a foreign key costs no
  extra render. `processClip` and freeze do not do this (freeze refuses a
  chain with a sidechain).
- **Simple mode**: one chain per track (`setChain`, order, rollback on
  errors). The + of a chain is one op, `addPlugin`/`linkPlugin {track | group,
  at: chain}`: the end of the own chain as `setChain` sees it (sends and a
  shared module behind it stay), a MIDI effect in front of the instrument;
  an error leaves no module behind. The list and its search offer only the
  classes that fit (`chainClasses`, `classes` of `pluginPicker`, `class` of
  `listPlugins` with commas). Further: linked instances (`linkPlugin`: copy with the same settings, own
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
- **Track window** (Flow UI): a click on the head of a track in the
  timeline (not on its buttons; a double-click on the name still renames)
  opens a floating window `#trackWin` with only that track: the Simple chain
  row (`simpleChainRow`, the same as in the Routing panel: modules, +,
  output, sends), for a MIDI track Replace/Pick instrument (`pickInstrument`)
  and its Parameters, the output (Main or a group, `setGroup`/`setChain`),
  the inputs (cells of the `In:` rows) and the row and column of the track
  in the matrix (`matrixCell`, only what the matrix allows or has). It has no
  data of its own: every control sends the op of the Routing panel, the next
  state draws it again (`renderTrackWin` from `applyNodeUi`/`renderRouting`).
  The parameter card of a module of the track opens in the window instead of
  the Routing panel. A second click on the same head, Esc or a click outside
  close it; a click on another head switches. Test project and guide
  `track-window`.
- Read view `routingState`: without `compact` with the cell matrix for the
  UI (per cell reason, feedback and sidechain reason); `compact` without it,
  `compact` + `reasons` the same reasons grouped per source (`allowed`,
  `blocked {reason: [targets]}`, each for edges, feedback, sidechain) — for
  agents (MCP `detail: true`; field test 1l: the matrix had 126,000
  characters).
- **The Flow UI asks for the cells only when it shows them**: `matrix` in
  `state` and `routing` (`MatrixCells`) is `false` (no cells), a list of ids
  (only their rows and columns, `matrixOf` names them) or `true` (all).
  `matrixNeed()` in `flow.html` picks it: all for the Routing tab in Complex
  (docked, floating or in a pop-out window), track and modules of its chain
  for the track window, else none. If the last state lacks cells that are
  needed now (Complex or the window just opened), `loadMatrix()` fetches
  `routing` and draws again. With `matrix` every chain has `sendTargets`, the
  modules a new send may go to (+ send in Simple, Mixer and track window); a
  MIDI track with an instrument also has `postSendTargets`, the modules the end
  of its chain may send its sound to (post-fader send from the last module, not
  into the master chain). Both lists leave out the modules in the chain of any
  track or group: a second input would take the module out of that chain. Such
  a cable is still possible with `connect` and in Complex. Test:
  `send_targets_flow`. `compact` also
  shortens long lists of warp markers, so the UI does not use it. `state {only}`
  without `routing` skips the cells. Test: `matrix_on_demand_flow`,
  `compact_state_flow`.
- Track indexes of the API count only user tracks (`userTracks`), modules
  and void are invisible; new user tracks land before the routing tracks.
  A new track without a name is called "Track N", N = number of tracks
  without their lanes, the next free one if that name is taken; the name is
  stored and stays when tracks before it go (patch
  `tracktion-keep-numbered-track-names`, test `new_track_names_flow`). Lanes hang on at the back and take
  the next indexes — the stable address is the track name
  (`docs/decisions/2026-10-24-spurnamen-als-adresse.md`). `executeOp`
  turns a name in `track`/`insertTrack`/`toTrack` and in `reference: {track}`
  (the other side of `compareVoice`, `compareDrums` …) into the index; a name that
  matches no track fails before the handler with `no such track: <name>`
  and changes nothing (before, the handler read it as index 0). In
  `connect`/`disconnect`/`setEdge` a track name in `from`/`to` becomes
  `t<index>` the same way (next to module and group names); a name that
  is a track and a module or group at once fails with `ambiguous name: X
  is track t<i> and p<N> - use the id`, an unknown name stays `no such
  node: X`. If X is the name of a plugin in the project, the error adds the
  ids (and labels) of its modules and how to name one — a plugin name is no
  address, because two modules can hold the same plugin.
- **The routing is remembered** (`RoutingGraph` in `Routing.cpp`): lists of
  tracks, modules and groups, edges, sidechains, group paths and the fader
  of every track are read once per edit and kept until the tree of the edit
  changes. Before, every `levels` and `state` walked all cables for every
  track (`docs/limits-strategies.md`, step 1). Rules:
  - A `ValueTree` listener on the edit makes the graph old at **every**
    change, except the few properties a fader move writes. So a new property
    costs a rebuild, never a wrong routing — do not turn this into a list of
    what counts.
  - Only what the tree decides goes in. No levels: automation and LFOs move
    them without a change of the tree.
  - A change replaces the graph, it never clears one that is being read, and
    the lookups hand out copies: a loop may delete what it walks over
    (`removePluginModule`).
  - Not kept: while an edit loads, off the message thread, and in the middle
    of a change (tracks in the tree and track objects differ).
  - `UNIDAW_ROUTING_CHECK=1` compares at every lookup what the graph is made
    of, and after every command everything read from it, with a fresh reading;
    unidaw aborts at a difference. Test `routing_memory_flow`; other tests run
    with it too (`UNIDAW_ROUTING_CHECK=1 UNIDAW_TESTS=… bash tests/run.sh`).
- `ensureRouting` runs at every load: creates void and main track, cleans up
  half feedback edges and migrates old edits — v0 (plugins of the track →
  module chain up to Main, 4OSC of the MIDI track → instrument module, lane
  synths out), v1 (track output to master → main send, module plugin → rack
  wrap); edit field `dawdRouting=2`.
- `treeCompact` updates the track ids in `connect`/`disconnect` actions.
- Deleting a track (`deleteTrack {track}`, `ops/Session.cpp`, 2026-12-18):
  the group track with its lanes and its freeze track; the modules only it
  feeds (BFS from `t<i>` over the edges, without main, groups, other tracks
  and master modules; a module that any other node also feeds — normal or
  feedback edge — stays, and so does everything behind it) go with
  `removePluginModule`. Edges into the track (sends onto its input,
  feedback) are cut first, while the `t<i>` ids still hold; sidechain keys
  from it fall away through `pruneSidechains`. Song marks drop its name. A
  take lane is refused (the whole track or nothing). One process action
  with focus "song" ("Song: Arrangement"), one undo step (snapshot). Flow
  UI: trash button in the track head, click twice, Undo in the status line.

## Instrument layers

Since 2026-12-25 (`InstrumentLayers.{h,cpp}`, `ops/Layers.cpp`, graph part in
`Routing.cpp`; decision `docs/decisions/2026-12-25-instrument-layers.md`): a
MIDI track plays several instruments as one, each with its own filter.

- **Graph**: every layer is a normal instrument module, so presets, windows,
  parameters and automation work per layer. The track (or its last MIDI
  effect) feeds all of them, all run into one module with the built-in
  `Layer Sum` (passes audio on, not in `listPlugins`), the chain goes on
  behind it: `t0 → p1, p2 → p3 (Layer Sum) → effects → main`. There is no
  second data store: a stack is what the graph shows (`stackAtSum`). Wired
  differently by hand (a branch inside a layer, an instrument another track
  also plays) it is no stack any more and shows as complex.
- **One element of the chain**: `deriveChain` lists the modules layer by layer
  and the sum last; `routing.chains[].stack` `{sum, layers: [{id, plugins}]}`
  says what belongs together. `setChain` keeps the stack whole; the sum alone
  stands for all of it, one layer without the sum is an error. Fader, clip
  level (`syncClipLevels`), `addPlugin at: start` of an effect and the
  post-fader sends sit behind the sum. An effect of one layer:
  `addPlugin {after: <layer>}`. A send out of a layer is allowed, marked
  `layer send …` in `complex` (it goes past the track fader).
- **Filter** (`LayerFilterPlugin` before the rack of the instrument): lowest
  and highest key, lowest and highest velocity (both as played, before the
  transpose), transpose, on. A note-off follows its note-on also after the
  filter changed. Controllers, bend and pressure reach every layer. It works
  at any instrument module, also without a stack.
- **Level and pan** of a layer are kept with the filter; `syncLayers` (after
  every changing op and at load) puts them on the last module of the layer.
  A single instrument has none: its level is the track fader.
- **Ops**: `addLayer {track, name, format?, uid?, label?, …filter}` (the
  first call builds the sum), `setLayer {plugin, on?, lowKey?, highKey?,
  lowVelocity?, highVelocity?, transpose?, volumeDb?, pan?}` (fine-tuning,
  merged per module), `removeLayer {plugin}` (with its effects; not the last
  one). `removePlugin` of a layer does the same and refuses the sum.
  `pickInstrument {layer}` replaces one layer, filter and level stay; without
  `layer` it is an error on a track with several. `routing.plugins[].layer`
  carries the values.
- **Freeze**: the frozen audio would run through every layer and add up. The
  filters let no audio through; it goes into the sum through a send of the
  track that is no edge of the matrix (`addFreezeBypass`).
- Recipes (edges of the stack, then `setChain`, then `setLayer`) and mixer
  snapshots carry the layers. The licence check and the second render for
  random sounds ask every layer (`instrumentsOf`).
- Flow UI: "+ Layer" behind the instrument in the Simple chain row and in the
  track window, then one box with a line per layer. Test
  `instrument_layers_flow`, test project and guide `instrument-layers`.

## External MIDI

Since 2026-12-26 (`ExternalMidi.{h,cpp}`, `opSetControllerNames` in
`ops/Processing.cpp`; decision
`docs/decisions/2026-12-26-external-midi-module.md`): the built-in instrument
`External MIDI` lets a MIDI track play a device outside unidaw.

- **A module like every instrument**: `pickInstrument`, `addPlugin`, layers,
  recipes, presets, undo and auto-branch work as usual. It sends the events of
  its track to a MIDI port and gives out silence. Settings (`setParameter
  {plugin, settings}`): `Port` (a port of this computer that receives, also one
  that is input and output in one, like most USB devices and Midi Through;
  `none`; a port that is gone stays in the list and in the song), `Channel` 1–16, `Protocol`
  (`auto`, `MIDI 1.0`, `MIDI 2.0`), `Delay` 0–500 ms.
- **Status**: `routing.plugins[].externalMidi` and `listParameters` give
  `{port, connected, protocol, channel, controllers?}`; `protocol` is the one
  in use. A device that comes back is connected again within about 2 s. That
  changes no version, so `position.externalMidi` gives `{<module id>: {port,
  protocol}}`, `protocol` `""` = not there (only with such a module); the open
  card follows it. `position.externalMidiPortSeq` counts the changes of the
  list of ports (looked at every 2 s): the menu Port of the open card then gets
  the new list.
- **Timing**: the audio thread puts each event with its due time into a FIFO,
  the thread "external MIDI" sends it then. The time runs with the samples
  and follows the clock slowly, one block ahead, so the jitter of the blocks
  does not reach the notes. Stop, a jump of the playhead, mute, another port or
  channel, a new edit and quitting send a note-off for each note still held
  and release the sustain pedal.
- **Note expression**: the clip plays it as MPE (channels 2–16). To a
  MIDI 2.0 port it goes as MIDI 2.0 on one channel: per-note pitch bend
  (range 48 semitones, sent first), poly pressure, and slide as registered
  per-note controller 74; each note starts with a per-note management message
  (detach and reset). To a MIDI 1.0 port the MPE stream goes as it is, before
  the first note the zone message (15 member channels) and the bend range;
  `Channel` then counts only for clips without expression.
- **Controller names**: `setControllerNames {plugin | track, names: {"74":
  "Cutoff"}, clear?}` (`""` removes one; unique, at most 32 characters, no
  number). They are state of the module, so they come along with the song,
  presets and recipes. `setControllers {controller: "Cutoff"}` takes a name,
  `clipNotes`/`clipPeaks` return `controllerNames`.
- **No sound in unidaw**: `render`, `renderStems`, `renderBatch` and
  `bounceNode` add `externalMidiNote`, `freezeTrack` and `previewPlugin`
  refuse. The way into the song is an audio track that records the output of
  the device.
- **Limits**: two notes of the same pitch at once share one per-note address
  in MIDI 2.0. The bend has the 14 bits of the engine. Sysex is not
  sent. Recording from a MIDI 2.0 keyboard: section "Recording expression per
  note".
- A test instance (`--interface-sim`) lists only the loopback and ports named
  `unidaw test …`; `tests/midi2_sink.py` is such a device (receives only).
- Flow UI: card of the module (status line above the part that scrolls,
  built-in view with the settings, Controller names), menu
  and label of the controller lane. Test `external_midi_flow`, test project
  and guide `external-midi`.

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
  hosting?}]`; Flow UI: Clip settings of the Audio editor, row "Clip plugins" (list, add, remove),
  the clip shows the chain in its name. Node action process per op,
  undo, `treeOpen`. Test `clip_chain_flow`.

## ARA editor on a clip

Since 2026-12-23 (`source/Ara.{h,cpp}`, op in `ops/Ara.cpp`; decision
`docs/decisions/2026-12-23-ara-editors-on-a-clip.md`): `setClipAra {track,
name, plugin, uid?}` opens the audio of one clip in an ARA 2 editor (VST3),
`{track, name, clear: true}` removes it with its edits.
`listPlugins {ara: true}` lists the installed ones (field `ara: true`).

- **Engine**: `TRACKTION_ENABLE_ARA=1` (and `JUCE_PLUGINHOST_ARA=1`: the
  plugin scan marks ARA plugins), SDK headers in
  `dawd/vendor/ARA_SDK` (Apache-2.0). The clip gets the time-stretch mode
  `ara` and the plugin description; the engine keeps one ARA document per
  plugin and edit (`ARADocumentHolder`), the plugin reads the source file
  itself and renders the clip in place of the engine — before clip gain,
  fades, clip plugins and the track chain, live and in every render.
- **Process**: ARA needs the component of the plugin in this process. The
  engine patch `tracktion-ara-instance-in-process.patch` marks the creation
  of such an instance (`PluginManager::isCreatingARAInstance`), and the hook
  of the sandbox leaves it alone. The same plugin as a module runs in its
  host process. A crash of an ARA editor therefore ends unidaw.
- **Loops**: one ARA region per pass; `tracktion-ara-loop-offset.patch`
  makes the first pass start at the offset inside the loop.
- **Selection**: an ARA editor shows only the clip the host names as
  selected. `openPluginWindow` names the clip of the window each time it
  opens, also when it comes back after an edit change (branch, checkout,
  undo); `tracktion-ara-own-view-selection.patch` tells only the editor of
  that clip, so two windows keep their own clips.
- **Edits**: they live in the ARA document, not in the plugin state. The
  engine writes them into the edit file (`ARADOCUMENT`); for undo of a
  window (`PluginWindows.cpp`, `stateOf`) unidaw compares and restores the
  archive of the one clip. While the window is open a change schedules the
  autosave (`AraWatch`).
- **Copies**: the engine names the edits after file and clip id, so a copy
  (`splitClip`, `duplicateClip`, `duplicateSection`) would start empty;
  `keepAraEditsForCopy` puts the archive into the state of the clip first.
- **Address**: `a<N>` with the id of the clip, only for `pluginWindow` (and
  `position.windows`). Closing after an edit books the process action
  `pluginWindow` with undo and auto-branch like a module window.
- **Refused**: setting an editor on a clip that is warped, stretched,
  reversed or transposed or whose file is missing; `warpClip`,
  `stretchClip`, `processClip`, `correctPitch`, `repairClip`, `setClip` reverse/transpose
  on a clip with an editor (`araClipError`).
- **Plugin missing** (another machine): state has `ara.problem`, the clip
  counts as missing media (`missingMedia`, kind `ara`) — render and analysis
  stop with an error, the edits stay in the song and are back with the
  plugin.
- **Visible**: `state` clips carry `ara {id, plugin, vendor, window |
  problem}`; Flow UI: row "ARA editor" in the Clip settings of the Audio
  editor, button "Edit in …" in its head, ARA before the clip name. The
  waveform shows the file before the edits. Test `ara_clip_flow` with the
  test plugin `plugins/testara` (built on first use).

## Linked clip copies

Since 2026-12-25 (`source/ClipAlias.{h,cpp}`; decision
`docs/decisions/2026-12-25-linked-clip-copies.md`): `duplicateClip
{alias: true}` links the copies with the clip. Linked clips carry the same id
in the clip property `dawdAlias`; each keeps its full content in the edit
file.

- **Writing**: every op that changes the content makes an `AliasEdit` before
  the change and calls `apply()` after it, before `autoSection` and the save:
  `setMidiNotes`, `editNotes`, `setControllers`, `quantizeClip`, `setClip`
  (not `rename`, `crossfade`), `stretchClip`, `warpClip`, `loopClip`,
  `processClip`, `correctPitch`, `repairClip`. The reply names the other clips in `linked`.
  One undo step, because undo is a snapshot of the edit.
- **How**: each linked clip is replaced by one built from the state of the
  edited clip, with its own id and its own properties (`isOwnProperty`:
  name, start, length, offset, mute, colour, crossfade …) and its own live
  chain. Loading a whole state avoids the conversions the engine makes when
  reverse, loop and tempo are set one by one.
- **Window** (offset and length): a clip that showed the same part as the
  edited one takes over its new window, in beats for MIDI and clips that
  follow the tempo; growing stops at the next clip of the lane. A clip
  trimmed differently gets the window that shows the same seconds of the
  file as before (`clipSourceTime` before, `toMaterial` after; mirrored by
  reverse, modulo the pass in a loop).
- **Trim** is not shared. Only when `trimClip` to the left goes past the
  start of the material, which moves the content inside the clip (notes
  shifted, silence in front of the file), `applyTrim` moves the offset of the
  others, so they stay where they sound.
- **Hidden notes**: `setMidiNotes` on a linked clip replaces only the notes
  this clip shows; those before its start or behind its end may sound in a
  longer copy and stay. New notes count from the clip start, also in a clip
  trimmed at the left (`mergeNotesRelative`).
- **Leaving the link**: `setClip {alias: false}`, `splitClipAt` and
  `cutClipTo` (both pieces), parts of a comp. An id that only one clip
  still carries counts as not linked (`aliasIdOf`). `undoDelete` gives the
  clip the content the others have now.
- `copies: true` keeps one target per link (`dropLinkedTargets`), the others
  follow. `processClip` refuses when a linked clip shows another part
  (`differentWindow`), `setClipAra` refuses a linked clip.
- **Visible**: `state` clips carry `alias` (same value = linked). Flow UI:
  link button in the clip bar and Ctrl+Shift+D, link sign before the name, a
  dashed outline on the clips linked with the selected or open one, "Copy is
  linked" and Unlink in the ± popover, a note in Clip settings. Test
  `clip_alias_flow`, test project and guide `clip-aliases`.

## Level per MIDI clip

Since 2026-12-18 (`source/ClipLevel.{h,cpp}`; decision
`docs/decisions/2026-12-18-midi-clip-level-behind-the-instrument.md`):
`setClip {gainDb}` on a MIDI clip is a level in dB (−48..24), not a
velocity scaling.

- **Place**: `ClipLevelPlugin` (`dawdClipLevel`) on the module track of
  the instrument, right behind its rack — before effects, fader, sends and
  the freeze tap (`ops/Freeze.cpp` inserts the tap behind it). Counted as
  infrastructure (`isInfrastructure`), so it is no module.
- **Values**: on the clip (`dawdLevelDb`); `midiClipLevelDb` falls back to
  the engine's clip volume of older projects, `setMidiClipLevelDb` sets
  that back to 0.
- **Steps**: per track group the start of every clip on a playing lane
  with its gain, sorted; a level holds until the next clip starts, 5 ms
  ramp before each start. Read in the audio thread from a shared pointer
  swapped under a spin lock.
- **Sync**: `syncClipLevels` after every mutating op in `executeOp` and
  after loading an edit (`Dawd.cpp`) — places, updates or removes the
  plugins; none for a track without a level, none at an instrument that
  plays other tracks too (`clipLevelBlocker`, `setClip` refuses there).
- **Visible**: `state` clips and the reply carry `gainDb`; Flow UI clip
  popover "Gain dB" (`#clipGainIn`, −48..24 for audio and MIDI). Test
  `midi_clip_level_flow`, test project and guide `midi-clip-level`.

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
- `compLane {ranges: [{track, start, end}], fadeMs?}`: several ranges of the
  takes of one track in one step — all ranges are checked first, then put
  into the comp in order; one node action `{ranges, fadeMs}`, one undo
  step ("Comp the best" of the take ratings, next section).

## Take ratings

After a recording with several takes unidaw rates them (2026-12-12; part 6
of the [producer agent concept](docs/producer-agent-concept.md), decision
[2026-12-11-producer-agent-goal-references-hints](docs/decisions/2026-12-11-producer-agent-goal-references-hints.md)).
unidaw measures, the agent judges. Code: `source/ops/TakeRatings.cpp`.

- **Op** `rateTakes {track, section? | start?/end?, against?}` (family
  processing, guards `no tree / no edit` and `recording in progress`,
  `mutating: false`): `track` is the track or one of its takes; at least
  two takes (lanes without the comp). Range default: the clips of the
  takes. Each take is rendered clip by clip (`render {track, name}` — also
  a muted lane; through its routing, without the master chain) and read at
  16 kHz mono; MIDI takes use their notes and are only rendered for
  `against`. It runs on the message thread like the other analysis ops
  (no job): a few seconds for a song of minutes.
- **Per bar** (bars of the sections with their tempo and time signature,
  numbered from the song start; a note or onset belongs to the bar of its
  nearest 16th) and take a score 0–100: 100 minus — timing: mean distance
  of the onsets (audio: level rise of 9 dB over 10 ms frames; MIDI: note
  starts) to the nearest 16th, `(ms − 10) × 1.5`, at most 50; pitch
  (audio, where at least 30 % of the sounding frames have a pitch): median
  distance of the YIN curve (`pitchcorr::track`) to the nearest semitone,
  `(cents − 12) × 1.2`, at most 50; clipping (3 samples ≥ 0.99): 30;
  MIDI: notes no other take plays in the bar (three takes or more) 15 each,
  at most 45, half the notes of the take with the most or fewer
  `60 × missing share`. A take silent in a bar where another plays (audio:
  under −50 dBFS or 20 dB under the loudest) scores 0. A bar where no take
  plays is not rated. Issues name the cause ("timing 60 ms off the grid
  (late)", "pitch 31 cents off", "clips", "2 notes no other take plays",
  "silent where another take plays").
- **Result**: `lanes [{track, name, playing, quality (mean of the bars),
  score, bestBars, issues {timing, pitch, clipping, gaps, wrongNotes} (bars
  with that issue), goal?}]`, `bestLane`, `bars [{bar, start, end, best,
  scores, issues {lane: [text]}}]`, `best [{track, start, end, bars}]` (the
  best take per bar, a tie goes to the best of the bar before, then the
  first take; neighbours merged), `redo [{start, end, bars, why}]` (bars
  whose best score is under 60, merged; `why` names the kinds: timing,
  pitch, clipping, wrong notes, gaps), `comp` (the `compLane {ranges}`
  command for `best`), `at`, `songVersion`.
- **against** `{point}` — a goal point whose `measure.against` names a
  reference (`op` compareDrums/describeDrums → compareDrums, otherwise
  compareVoice) — or `{reference, mark?, source?, drums?}`: each take as a
  file against that reference (the source shorthand of the analysis ops);
  `goal {score = 100 − 15 × deviations, deviations, top (3)}` or `{error}`
  (e.g. without the ONNX model), the take's `score` becomes `0.6 × quality
  + 0.4 × goal`.
- **Stored** in `<project>/take-ratings.json` (format
  `unidaw-take-ratings`, version 1, `ratings` — one per track, replaced
  by the next `rateTakes`), with `clips`: per take its clips as `id@start+
  length/offset`. A note about the project like the song goal: no
  version, no node action, no undo. `takeRatings {track?}` (read) gives
  the ratings with `stale: true` once a take changed (the comp lane does
  not count); `state` names a rated track with `takeRating {stale}` in
  `trackList`.
- **Flow UI**: a star `.ratebtn` in the head of a track with two takes or
  more (row with ● S M A ❄); without a rating it runs `rateTakes`, then it
  opens the card "Takes of <track>" (`#takeRateList` with score and
  issues per take, best ranges, `#takeRedoText`, `#takeRateGoal` — a goal
  point with a reference, shown when the song goal has one —, `#takeRateAgain`,
  `#takeMarkRedo` = a `batch` of `addSongMark {kind: redo}` per redo range,
  `#takeCompBest` = `compLane {ranges}`). Each take shows its score
  `.tscore` next to its name; its bottom bar (comping) outlines the ranges
  where it is the best take (`.cbest`) and hatches the places to redo
  (`.credo`); a stale rating shows dimmed. The UI loads the ratings with
  `takeRatings` only when the project changes or the `takeRating` fields
  of the state change (a rating came, went or got stale) — a project
  without ratings sends no extra op.
- **Test**: `take_rating_flow` (test project `take-rating`: three MIDI
  takes — scores, best per range, redo bar 4, read-only, file, stale after
  a change, `compLane {ranges}` one action and one undo step, error texts;
  audio takes from sine notes: in tune and on time beats 30 cents sharp,
  late with clipping, a gap; against a goal point with ONNX; guide via the
  API; `tests/take_rating_check.js` in headless Chromium: star, scores,
  outlines and hatching, Comp the best, Undo, Mark to redo, phone size).
  Test project and guide `take-rating`.

## Recording with the agent

The agent goes along with a recording (2026-12-13; part 7 of the
[producer agent concept](docs/producer-agent-concept.md), section 5).
Code: `scheduleTakeCheck` in `source/ops/TakeRatings.cpp`, the system
prompt in `source/ops/Agent.cpp`, `prepareTake`/`agentHint` in
`ui/flow.html`.

- **Prepare take**: a speech bubble `.prepbtn` next to the arm button of
  an armed track (not while recording) sends `agentSend {text: "Prepare a
  take on <track> for the section <section>.", context: "Prepare take:
  track <track>, section <section>"}` — the section is the selected one or
  the one under the playhead; the agent is started first if it does not
  run (`goalSend`) and the Agent tab opens. The agent does it with the
  existing ops (system prompt): `armTrack`, `loop {section, on: true}`,
  `inputLevel` for an audio track, and what to play from a goal point or a
  reference mark (`describeVoice {reference, mark, source}`). No new op.
- **Take finished** (the trigger of section 6, only this one here):
  `record {on: false}` checks every recorded track; one with two takes or
  more gets into `takeCheck` [track names] of the reply. After the reply
  unidaw rates these tracks one after the other in the background
  (`TakeCheck`; the result is that of `rateTakes {track}`, stored in
  `take-ratings.json` and in the event log like a rating by hand, no
  version). The message thread only reads the takes and loads an edit of its
  own with the track, its lanes and the modules its signal runs through
  (`copyForTakes`, external plugins of the chain load there again); the clips
  render on a worker thread (`DetachedRender` in `ops/Processing.cpp`: the
  engine waits half a second before every render, and long takes take long),
  pitch and onsets too. So commands, playback and undo go on: 32 tracks with
  two takes took 41 s in one go, now `position` answers in 0.03 s meanwhile.
  Nothing new starts while recording; a project that was closed or a take
  that undo took away gets no check, a change meanwhile makes the rating
  stale. Each track puts a chat
  event `hint` into the agent chat (`AgentCli::hint`, also while the CLI
  does not run): `{kind: "takeFinished", track, take (the new lane), ok,
  text}` — "New take Bass.3 on Bass: score 74. Best take: Bass.1 (88). Best
  per range: bars 1–2 Bass.1, bars 3–4 Bass.3. Redo: bar 4 (timing)." or
  "Cannot rate the takes of <track>: <error>". No model runs: the agent
  only hears of it when the user asks — or by itself with Speak up (song
  goal, hints). With Hints off (`song-goal.json`) there is no take check.
- **UI**: after a stop with `takeCheck` the status line says "rating the
  takes of …" and the UI polls `agentStatus` until the hint is there
  (`takeHintWait`, at most 5 min without a new hint); the hint shows in the status line with
  "Ask the producer" and in the chat as a box `.amsg.ahint` with "Ask the
  producer" (`.hintask`) and "Dismiss" (`.hintdismiss`, removes the box
  and, with `agentDismissHint {seq}`, the event from the chat unidaw keeps, so
  it stays away after a reload; error "no such hint: <seq>").
  Ask the producer sends "Comp the best takes of <track> and tell me what
  to play differently in the next take." with the context "Take hint:
  <text>"; the agent reads `takeRatings`, runs its `comp` command
  (`compLane {ranges}`), puts `addSongMark {kind: redo}` on each place to
  redo and says what to change — one step of the chat (box with Undo this
  step).
- **Without a playing device** (headless) the playhead does not run: a
  recorded MIDI take holds its notes at the section start and scores 0;
  the flow is the same.
- **Test**: `take_recording_flow` (own instance with the stub "claude",
  MIDI take over the Midi Through loopback, `MIDI_TESTS`; test project and
  guide `take-recording`; `tests/take_recording_check.js` in headless
  Chromium: Prepare take only on an armed track, Record, status line, hint,
  score of the new take, Ask the producer, Dismiss, phone).
  `take_check_many_tracks_flow` (32 audio tracks over JACK on a private
  PipeWire server: `position` under 0.5 s, a hint and a rating per track, the
  same rating as by hand, undo and quit meanwhile).

## Undo/redo

`undo`/`redo {steps?}` (`source/Undo.{h,cpp}`, ops in `ops/Tree.cpp`) work
through snapshots, not through the UndoManager of the engine — it knows
neither the node actions in `tree.json` nor auto nodes. Before and after
every undoable op (`isUndoableOp`: all with a node action — `record` in its
own way, below —, plus the fine tuning `setParameter`, `setEdge`, `setWet`,
`trackMix`, `groupMix`, `laneActive`, `pluginWindow` when closing after a change in the
editor) `executeOp` remembers the edit of the node (ValueTree after
`flushState`) and its actions. Whether the loaded edit belongs to the node it
asks by path (`editFilePath`); `te::EditFileOperations` would read the whole
file for that. Undo writes the before state into the node
file and loads it; if the op created a node through auto-branch (or
`bounceNode` its bounce node — redo restores it with the bounce as base —,
`applyRecipe` its branch),
it disappears (not if someone has branched from it by hand in the
meantime). If it carried a note, the reply says so (`removedNotes`,
`warning`); tree ops on it append the reason to "no such node". Redo
restores the after state, with the node (same id, base = state of the
parent node; note and label as with undo). Only the actions of the affected
node are rolled back — labels, favorites, terminate on the tree stay.
Which input feeds which track (`armTrack`, `assignInput`) is no undo step:
undo and redo keep the assignments of now (`withCurrentInputs`), only a track
that comes back with the step gets the ones it had. Test: `arm_track_flow`.
History: 50 steps per project, in memory; a new op discards redo;
`treeOpen`, `treeSeed`, `treeReset`, `treeDelete`,
`treeCompact`, `newEdit` and `openTestProject` clear it (`clearsUndo`),
`treeClose` clears it itself. With several open projects each one keeps
its own history (section "Several open projects"). `batch` creates one
step per command; an op that runs other ops as its steps
(`loadTrackPreset`, `applyRecipe`) is one step (`ctx.oneUndoStep`).
`undoDelete` stays for the toast after deleting and
removes an auto node that became empty in the process (node field `auto`).
A recording is one step, "record", from its start to its stop
(`beginRecordUndo`, `takeRecordUndo`): the state before the start waits in
the history until `record {on: false}` has collected the takes (or
`monitor {on: false}` or parking the project ended it). Undo takes the lanes
with their clips out of the song, redo brings them back; the files stay in
the project folder. What was changed while recording belongs to that step. A
recording that ended by itself (disk full) and still waits for its stop
refuses undo and redo. A take without notes whose node goes away again makes
no step.
Fader gestures over OSC (command with `osc` address,
`UndoStep::mergeKey`): if a step with the same address follows on the same
node in less than 1 s, `pushUndo` only moves the after state of the last
step — a gesture is one step (section "OSC remote control"). The sliders
of the Flow UI that change the song (faders, pan, sends, wet, feedback,
LFO depth, parameters) send `gesture` with every value (`dvGesture` in
`flow.html`): `ui:<n>` for one drag, also across a pause, `key:<control>`
for arrow keys within 1 s. A new slider does the same. Test:
`slider_undo_flow`. A `batch` that is one action for the user gives all its
commands the same new `ui:<n>`: Apply of a groove on all clips of a track
is one step (`reference_groove_flow`).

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
  pattern copy; linked clips that are cut leave their link.
- Automation is moved piece by piece: at every piece border a point holds
  the value of the old curve; points that change nothing fall away again — a
  curve outside the range keeps exactly its points.
- **Markers** (2026-10-25): named points in time next to the sections, in
  the edit under `DAWDMARKERS` (so per node, undo through the snapshots).
  The time helpers take them along like clips: insert shifts, remove deletes
  those in the range, reorder moves them with their piece (switch
  `markersFollowTime` in `EngineHelpers.cpp`; recommendation, 2026-10-25),
  `duplicateTime` copies them with a unique suffix ("Drop 2", 2026-10-25).
- **Song marks** (2026-12-11): time ranges with tracks and a note in the
  edit under `DAWDSONGMARKS` (section "Song marks for the agent"). The
  time helpers take them along: insert shifts those from the spot and
  stretches one that reaches over it, remove deletes those inside and
  trims those over an edge, reorder moves them with the piece of their
  start, `duplicateTime` copies those wholly inside the range (new id).
- **Subsections** (2026-12-20): named ranges inside a section in the edit
  under `DAWDSUBSECTIONS` (section "Subsections"). The time helpers treat
  them like song marks; `duplicateTime` copies them with a unique suffix
  ("Fill 2").
- **Flow UI**: `+ Section` (`#secAddBtn`, in the label of the Sections row;
  guide place `section-add`) and the search command "New section" run
  `addSectionUi`: after the selected section, else at the end, scrolled into
  view, Undo in the status line. A double-click at the edge of a section or
  in the free lane still inserts one there. Test: `add_section_flow`
  (`tests/add_section_check.js`), test project and guide `add-section`.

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
  drag = `setVideo {offset}`; test `video_bar_flow`). `syncVideo(t)` runs in `drawPlayhead` with
  the playhead time of the UI: stopped it seeks to the middle of the
  frame under the playhead (a time on a frame border would show the one
  before), playing it plays and corrects drift by the rate (0.9–1.1),
  above 0.25 s it seeks. Outside the video the picture is hidden. Clock
  and video follow the playhead also while the timeline is not on screen
  (another tab in front of it, a pop-out window without it).
- **Content of the timeline clips** (`clipContent` in `flow.html`): the
  timeline asks for `clipPeaks`/`clipSpectrogram` through a queue with one
  job per clip — at most `CLIP_REQUESTS` (2) requests open, one per content,
  clips in view first. A redraw replaces the waiting job, a reply also
  paints the element drawn meanwhile. New content in timeline clips goes
  through it, never with an `api` call per clip. The answer is kept
  (`peakCache`) under `content` of the clip in `state`: a fingerprint of the
  notes (with velocity and expression) and controllers or the file, of which
  second of it plays where, and of the length
  (`clipContentId` in `EngineHelpers.cpp`; not with `compact`). So a fader
  move, undo, a moved or renamed clip ask for nothing, and copies share one
  answer. Whatever changes the answer of these two ops has to go into the
  fingerprint. Zooming in paints the coarser answer until the finer one is
  there. Tests: `clip_requests_flow`, `timeline_view_flow`.
- **Clip open in the MIDI editor**: `prEdit.content` is the fingerprint of the
  notes the roll has (`content` in the reply of `clipPeaks` and
  `setMidiNotes`). If `state` has another one, somebody else changed the clip:
  `prReloadNotes` merges the notes of the song with what the user is changing
  (`prMergeNotes`). A save asks first, since `setMidiNotes` sends all notes.
  Test: `roll_outside_flow`.
- **Clips in the page** (`syncClips` in `flow.html`): only the clips in view
  and `CLIP_MARGIN` (600 px) around it are elements; scrolling, zooming and a
  new size bring the others in, in the order of the track. Out of view stay
  the selected clip, the tab stop of the keyboard grid, the clip a guided
  step points at and one that is dragged. Code that needs a clip asks
  `clipEl(track, name)` or `clipFind(selector)`; the keyboard grid
  (`kbdGrid`) works on the state, not on elements. Test:
  `timeline_view_flow`.
- **Zoom of the timeline** (`zoomBy`): a step stretches the drawn picture
  (`zoomPreview`, `scaleX` on the lanes), `ZOOM_SHARP_MS` (150 ms) after the
  last one, or when the mouse moves on without Ctrl, it is drawn sharp
  (`zoomSharp`). `pps` is the new zoom at once.
- **Playhead of the UI** (`trackPosition` in `flow.html`): runs by the
  clock between the `position` answers. An answer counts for the time
  between request and reply, so a late one does not throw the playhead
  back; less than 0.3 s ahead of it, the playhead gives way by at most
  10 ms per answer, further away it jumps (loop, seek from outside).
  Answers asked for before an own play/stop/seek are ignored. Tests with
  late answers: `late_replies_flow`, `video_flow` (`uiJumpMs`).
- **Play starts where the clock stands** (`restPos` in `flow.html`): the
  Flow UI always sends `from`. Stopped, the playhead is at the play cursor,
  else at the start of the loop range (a selected section), else where Stop
  left it, at the song end at 0. The op `play` without `from` keeps its
  default, the loop start or 0
  ([decision](docs/decisions/2026-12-30-play-starts-where-the-clock-stands.md),
  test `play_from_playhead_flow`). Push 2, Mackie Control and OSC send
  `from` by the same rule (`restPosition` in `ops/View.cpp`). For that the
  daemon keeps the play cursor per open project (`ctx.playCursor`): the UI
  sets it with `playCursor {at}` (`setCursor`, `null` = none), `position`
  carries it as `cursor`, and the UI takes over a change from elsewhere.
  No version, no undo, not saved
  ([decision](docs/decisions/2026-12-30-controller-play-starts-at-the-clock.md),
  test `controller_play_flow`).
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
the clip popover use, the backend checks the rules. The Timeline edits only
the structure (clips as a whole); what sounds inside a clip is edited here
and in the MIDI editor (decision
[2026-12-20-timeline-structure-editors-content](docs/decisions/2026-12-20-timeline-structure-editors-content.md)):
the button Clip settings (`#aeProps`, `#prPropsBtn`, `openEditorClipPop`)
opens the content part of the clip popover (`openClipPop (…, 'content')`:
audio gain, fades and curve, reverse, normalize, transpose, speed, loop
passes, warp — detect, mode, or the markers as a list "second = beat" per
line —, clip FX, clip plugins; MIDI level and transpose, both with the
value the clip has now), the ± in
the timeline its place part (name, start, length, copy, favorite,
crossfade, 3D spectrum). Quantize sits in the Clip settings of the Notes
panel: fields Grid, Strength % and Swing % (`quantizeFields`, start with the
values of the last run) and their button `#prQuantBtn`, which acts at once.
Test: `quantize_fields_flow`, test project and guide `quantize-fields`.
In the timeline loop restarts and warp markers only show.

- **Flow UI**: component `audioed` (`#audioEdStrip`), not in the default
  arrangement. A double click on an audio clip in the timeline
  (`openAudioEditor`) puts it into the area of the MIDI editor (otherwise the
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
- **Chop**: a drag across the body of the clip (not on a handle) marks a
  range (`ae.sel` in clip seconds, 1/16 grid, Shift = free; a click clears
  it, without a redraw, so a double click still sets a warp marker). The
  button Chop (`#aeChop`, off without a range) puts that range of the file
  as a new clip on the same track at the playhead: `addClip {file,
  section, start, sourceStart, sourceLength, name: "<clip> chop", gainDb?}` — one
  op, one undo step. `clipPeaks` names the file the clip plays (`file`,
  the unwarped original) with `sourceStart`/`sourceEnd`; between them the
  warp markers map clip seconds to file seconds (`aeSourceAt`). The chop
  lands like any `addClip`: into the playing lane of the track (the first
  added clip opens a lane). A looping or reversed clip is refused in the status line; an overlap at the
  playhead comes back from `addClip` with the hint to move the playhead.
  The chop has the gain of the source clip (`addClip gainDb`, -48..24,
  audio only), so it is as loud as the marked part, but not its fades,
  transpose, stretch, live plugins or ARA edits; the status line names
  transpose, live plugins and ARA edits it leaves out. `addClip name` sets the clip name, unique on the lane.
- **Find similar** (decision
  `docs/decisions/2026-12-23-find-similar-from-the-song.md`): the
  window `#similarPop` (`openSimilar`) lists the samples of the libraries,
  or the presets of the instruments (switch at its top), that sound like a
  part of the song. It opens from the head of the Audio
  editor (`#aeSimilar`: the marked range, else the whole clip), the clip
  popover (`#clipSimilar`) and the track window (`#trackWinSimilar`: the
  range selected in the ruler, else from the first clip on, at most 60 s).
  It sends `findSamples {like}` with `{track, name, start?, end?}` (an audio
  clip, seconds from the clip start) or `{track, start, end}` (the track
  after its chain). `clipReference` (`ops/Library.cpp`) turns the clip into a
  range of the file it plays (`clipSourceTime`: tempo, warp, reversed; in a
  loop the longest stretch without a restart), before gain, fades and
  plugins. `track` in `like` is a name or an index; a silent reference is an
  error, a whole clip does not find its own file. ▶ plays a hit in the
  browser, + puts it at the playhead (`addClip`, one undo step) on a new
  track or the chosen audio track. Without analyzed samples the window says
  so and offers Analyze (`analysisLine`), says while it runs that the
  hits come later, then searches by itself; a
  reference from a locked folder shows the reason and the folder. The window
  stays open while the playhead moves; Esc, × or another project closes it.
- **Find similar, Presets** (`#similarPresets`; from the track window
  directly: `#trackWinSimilarPresets`): `findPresets {like, installed: true}`
  with the same references. `installed` leaves out the catalogs of plugins
  this computer does not have (`installedPluginKeys`) and names them in
  `notInstalled`; the window shows them and the number of presets without a
  vector (`unembedded`). While the plugin scan runs (after the start, or a
  slow file in `scanPending`), a plugin it has not found yet is in
  `notScanned` instead, with `scanning: true` and a `note`
  (`pluginScanRunning`); the window says so and searches again when the scan
  is done (`similarAfterScan`: `listPlugins` waits for it). ▶ = `previewPlugin {preset}`: the preset plays the
  phrase of the plugin preview in a throwaway edit. + loads it on a new MIDI
  track named after the preset (`createTrack {instrument, preset}`) or on the
  chosen MIDI track: its instrument is replaced (`pickInstrument {preset}`),
  or, if it is the same plugin already, only gets the sound (`loadPreset`) —
  one undo step each way, Undo in the status line. The catalog vectors come
  from one fixed phrase, so the order is a rough one; `matchSound` renders
  the candidates and is more exact.
- **Test**: `audio_chop_flow` (test project and guide `audio-chop` walked
  via the API — the chop has the peaks of the marked bar, unique names,
  undo/redo; `tests/audio_chop_check.js` in headless Chromium at 1366 × 768
  and 390 × 844: the drag marks without an op, a click clears, Chop with
  the playhead in the clip is refused with the hint, at the free section
  exactly one `addClip`; a clip at -9 dB gives a chop as loud as the marked
  part in the render). `find_similar_flow` (test project and guide
  `find-similar`, own instance: hint without analysis, clip range, reversed,
  looped, track by name, error texts, locked folder;
  `tests/find_similar_check.js` at 1366 × 768 and 390 × 844: mark → Find
  similar → Analyze → ▶ → + with one `addClip`, clip popover, track window).
  `find_similar_presets_flow` (test project and guide `find-similar-presets`:
  installed plugins only, class filter, previews of a program, a file and an
  explored sound, `preset` of `pickInstrument`/`createTrack` in one undo step
  with the values of `loadPreset`, errors change nothing;
  `tests/find_similar_presets_check.js` at both sizes: the way from the clip to
  the loaded preset).
  `audio_editor_flow` (test project and guide `audio-editor`
  walked via the API with names; `tests/audio_editor_check.js` in headless
  Chromium at 1366 × 768 and 390 × 844: the double click opens it without
  an op, each drag and button sends exactly its op, the daemon has the
  result).

## Pitch correction

Notes of a monophonic audio clip (voice, lead, bass) shown with their
pitch and corrected one by one (decision
`docs/decisions/2026-12-11-pitch-correction-approach.md`).

- **Analysis** (`source/PitchCorrection.{h,cpp}`, `pitchcorr::track`): own
  YIN tracker on the file at 16 kHz mono — hop 5 ms, window 25 ms, 65..1000
  Hz, threshold 0.15, parabola at the minimum, median of 5; below −50 dBFS
  no pitch. The notes come from basic-pitch (`Transcription.h`);
  `fitNotes` drops overtones — basic-pitch is polyphonic and hears a loud
  overtone under a sharp formant as a second note: a note more than half an
  octave off the curve goes if one on the curve (within a semitone) covers
  at least half of it —, trims overlaps (monophonic), joins a held note basic-pitch
  split (same pitch, gap < 20 ms), drops notes under 50 ms, folds the curve
  into the octave of each note and takes its centre (median of the inner
  80 %) and drift (10..90 % spread). The analysis is cached per file (path,
  size, time); it always reads the source of the clip, never the corrected
  file.
- **Edits** (`correctPitch`): per note `shift` (semitones), `snap` (0..1
  pull of centre + shift to the nearest tone of `scale`: chromatic or
  `<root> major|minor`) and `flatten` (0..1 of the deviation from the
  centre taken out). `shiftCurve` turns them into semitones per frame (0
  outside the notes, moving average over 25 ms against clicks).
- **Render**: Rubber Band R3 directly (`OptionEngineFiner`,
  `OptionFormantPreserved`, `OptionProcessRealTime` with
  `OptionPitchHighConsistency`, channels together): the whole source file
  in blocks of 256 samples, the pitch scale set per block from the curve,
  start pad and start delay of the stretcher compensated — in the audio and
  in the curve: a new pitch scale acts on the samples that come out next,
  which are behind the input by both (about 90 ms at 44.1 kHz; without
  that `flatten` doubles a 5 Hz vibrato) —, 32-bit float WAV
  `media/<clip>-pitch<n>.wav` next to the source (origin recorded for the
  licence block). The file is as long as the source, so the clip keeps
  offset, length, loop, warp markers, reverse and tempo; only its file
  changes. About 1.3 s for 8 s of audio.
- **Data on the clip**: child `DAWDPITCH` {source, file, scale} with one
  `NOTE` {start, end, center, pitch, shift, snap, flatten} per edited note
  (seconds of the file; matched to the analysed notes by start). Every
  change renders again from the source with all edits; no edit left or
  `clear: true` gives the clip its source back. state clips carry `pitch`
  {edits, scale, original, file}. One process action per call, undoable
  (`isUndoableOp`). `processClip` takes `DAWDPITCH` into its `ORIGINAL`
  (clear brings it back); a processed clip refuses `correctPitch`. A pitch
  corrected clip refuses `trimClip` before its file start: the source has no
  silence before it, the next edit or `clear` would move the audio.
  `treeCompact` deletes pitch files nothing points to.
- **Flow UI**: Audio editor, button Pitch (`#aePitch`) in its head shows the
  overlay and the bar `#aePitchBar` (scale, Snap, Flatten, Reset). Notes are
  bars (`.aenote`, `data-note`) at their target pitch over the waveform,
  placed by the `spans` of `analyzePitch` (seconds from the clip start via
  `clipSourceTime`, so loop and warp show right); the measured curve dim,
  the corrected one in the accent colour. Click = select, vertical drag =
  shift in semitones; the buttons act on the selected note or all notes.
- **Without building blocks**: without basic-pitch both ops name
  `tools/fetch_ml.sh`; without Rubberband `correctPitch` does.
- **Test**: `pitch_correction_flow` (test project and guide
  `pitch-correction`; the corrected clip rendered and measured again;
  `tests/pitch_correction_check.js` in headless Chromium at 1366 × 768
  and 390 × 844).

## Audio repair

Clicks taken out of an audio clip, and a noise at one spot replaced by what
was around it (2026-12-26, decision
`docs/decisions/2026-12-26-audio-repair-on-the-clip.md`).

- **Clicks** (`source/AudioRepair.{h,cpp}`, `repair::findClicks`): a linear
  prediction model (order 32, per 2048 samples) shows which samples stick out;
  each one is looked at again with a model of the clean sound before it (from
  behind it with one of the sound after it), which gives its borders to the
  sample. It counts when it is over within 6 ms and higher than `limit` times
  what the models cannot predict around it (sensitivity 0..1 = 40..6.4 times).
  Not clicks: the edges of a saw or square wave (four in a row at the same
  distance), the hard start or end of a note (the level changes by more than
  a repair would take away). `repairClick` solves for the samples of the click
  (least squares over an order-80 model of 2048 samples on both sides).
- **Regions** (`repair::repairRegion`): time x frequency, at most 5 s. The
  8192 samples before and after are carried on through the region (Burg
  models, order up to 1000, crossfaded), shaped noise fills what they lose
  against the spectrum measured around it. With `fLow`/`fHigh` only the
  difference in that band is applied, so the rest of the sound at that moment
  stays. No learned model, same result on every render.
- **Limits**: a region rebuilds what goes on around it — held notes, noise,
  room —, not a note that started inside it. Two clicks closer than about 6 ms
  may count as one or stay.
- **Data on the clip**: child `DAWDREPAIR` {source, file, clicks
  ("start:end" in samples), sensitivity} with one `REGION` {id, start, end,
  fLow, fHigh} per region (seconds of the file, Hz, 0 = open). `clicks`
  replaces the set of repaired clicks, `start`/`end` add a region, `remove`
  takes regions back, no repair left or `clear: true` gives the clip its
  source back. Every change renders the source again (clicks, then regions in
  their order) to `media/<Clip>-repair<n>.wav` (32-bit float, as long as the
  source, origin recorded), so offset, length, loop, warp, reverse and tempo
  stay. Clip seconds go through `clipSourceTime` both ways.
- **Order**: repair, pitch correction, clip FX. A pitch corrected or processed
  clip refuses `repairClip`; their `clear` brings the repaired clip back. A
  repaired clip refuses `trimClip` before its file start.
- **Flow UI**: Audio editor, button Repair (`#aeRepair`) shows the clip as a
  spectrogram (`clipSpectrogram`, 30 Hz..20 kHz) with the bar `#aeRepairBar`:
  sensitivity, Remove clicks, Repair mark, Take back. Clicks are ticks
  (`.aeclick`, red = found, green = repaired; a click toggles one), a drag
  marks a box (`#aeMark`, no grid; at the bottom or top edge open), repaired
  regions are green boxes (`.aeregion`, click = select).
- **Test**: `audio_repair_flow` (own signals compared with the clean ones;
  test project and guide `audio-repair`; `tests/audio_repair_check.js` in
  headless Chromium at 1366 × 768 and 390 × 844).

## Harmony view

What happens musically in the song or the reference, in one panel
(2026-12-08): chromagram over time, key with its scale, chords and
sections.

- **Data**: `analyzeHarmony {file? | section?/start?/end?/track?, bpm?,
  firstDownbeat?, beatsPerBar?, columns?}` (`ops/Analysis.cpp`, next to
  `analyzeStructure`) — one pass of `computeFeatures`, `detectTempoCurve` (or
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
  `refParams()`); Analyze (`#harmRun`) asks for 384 columns. For the
  song it passes the grid of the project (`harmonySongGrid`: `bpm`,
  `beatsPerBar` in quarters and `firstDownbeat` from the sections), so the
  sections lie on the bars of the project also on held chords without
  drums, where `detectTempo` misses (2026-12-11: 100 BPM 4/4 heard as
  150 BPM 3/4). A given grid is a steady one: with a tempo or time
  signature change between sections, or a ramp, the panel sends none and
  the grid is detected; it follows the tempo (tempo curve of a recording). One 2D
  canvas (`harmonyDraw`): sections on top (colour per letter), chord names
  below, then 12 chroma rows (C at the bottom, notes of the key tinted, the
  label column bright for the scale and white for the tonic), bar lines
  from `downbeats`, a seconds axis. The tooltip names time, chord and
  section; a click into the view of the song sets the play cursor
  (`cursorPos`). A new project clears the view.
- **Test**: `harmony_view_flow` (key, sections A B A B at the bar borders,
  chroma of the C and F bars, the rendered song as a file, range, error
  texts, guide via the API; `tests/harmony_check.js` in headless Chromium:
  View menu → + Harmony, Analyze draws, click sets the play cursor; held
  chords at 100 BPM without drums: the panel passes the project grid and
  the sections lie on its bars, a tempo change leaves the grid out). Test
  project and guide `harmony-view`.

## Device views

The user or an agent builds the panel of an instrument or effect from
controls instead of the list of sliders (decision
[2026-12-25-device-views-per-type](docs/decisions/2026-12-25-device-views-per-type.md)).
Without an own view the built-in one shows
([2026-12-26-built-in-device-views](docs/decisions/2026-12-26-built-in-device-views.md)).

- **Built-in views**: `dawd/device-views/<format>-<uid>.json` (source
  `shipped`), same format as an own view, `param` names only, one per
  built-in device with parameters. A new built-in device brings its file:
  the important controls first, big knobs (2x3) for the one or two that
  matter most, 4 columns, short labels (about 9 characters per cell). A
  device without a file gets one made from its parameters (source
  `generated`, `generatedView` in `ops/DeviceViews.cpp`): at most 24
  controls ranked by name (`importance`) and measured profile, without
  host plumbing (bypass, MIDI CC …), in the order of the plugin; neighbours
  that begin with the same words get them as a heading, attack/decay/
  sustain/release of such a group become an envelope. Nothing is stored.
- **Data**: one own view per device type (`profileSlug`: format + uid),
  `<config>/device-views/<format>-<uid>.json`, format
  `unidaw-device-view`, version 1, `pluginName`, `columns` (1..12),
  `elements [{type, param | params, id, x, y, w, h, label?}]`. Cells count
  from 0, one row is half the height of a knob. `id` is the `paramID`: the
  answer names the parameter as the plugin calls it now, `missing: true` if
  it is gone. No version, no node action, no undo.
- **Types**: `knob` (1x2), `slider` (2x1; higher than wide = vertical),
  `switch` (1x1), `choice` (2x1, a setting or parameter with at most 64
  values), `envelope` (4x3, `params {attack, decay, sustain, release}`),
  `value` (1x1, only shows), `label` (2x1, text in `label`). `param` is a
  parameter or a setting (`pluginSettings`); knob and slider take numbers.
- **Controls that do nothing now**: the file of a built-in device lists in
  `needs` what its controls depend on, `[{params: ["Time 1"], of: "Sync 1",
  is: ["Free"]}]`. `of` is a parameter or setting (a list: one of them is
  enough); the condition is `is` or `not` (options, or numbers in the shown
  unit), `above` or `below`; all rules of a control must hold. Only what is
  sure from the DSP: with an unmet rule the render does not change at any
  value of the control. If it also depends on the signal (Ratio of the
  Compressor), `say` holds the text. `getDeviceView` returns the rules for what stands
  on the view, also on an own one, with the values of `of` in `parameters`
  and `settings`; a parameter carries the measured `needs` of its profile
  too. The UI (`dvUnmet`, `dvIdle`) draws the control faint, names the reason
  in the tooltip and, when it is used, in the status line; a rule with `say`
  is only said. A curve, modifier or route on `of` counts as set. A new
  built-in device brings its rules.
- **Ops** (`ops/DeviceViews.cpp`, family session): `getDeviceView {plugin}`
  (`view`, `source` own | shipped | generated, `own`; `builtin: true` = the
  built-in one below an own view; `view` null only without parameters, as
  the Sampler; plus `parameters` and `settings` with the values of
  everything on it, `options` on a choice), `setDeviceView {plugin, view:
  {columns?, elements}}` replaces the whole view — an element without x/y
  goes to the first free place, overlaps are refused, an error changes
  nothing —, `deleteDeviceView {plugin}`, `listDeviceViews`. `plugin` is a
  module or a plugin at a clip. `position.deviceViewSeq` counts changes, so
  an open card follows an agent.
- **Flow UI** (`deviceViewSection`, `dvControl`, `dvEditor` in `flow.html`):
  in the card of the module My view / Built-in / All parameters (`#dvShow`,
  `#dvBuiltin`, `#dvAll`), Edit (`#dvEditBtn`, starts from the view shown)
  and without an own view Build a view (`#dvBuild`, empty grid). The editor adds
  controls (`.dvpal [data-add]`), drags them in whole cells (corner =
  size, same size = change places; arrows, Shift+arrows, Delete), binds the
  selected one (`.dvprops [data-bind]`); only Done (`#dvDone`) saves. A
  control sends `setParameter`, at most one at a time, all along the drag
  (`dvSender`), with `gesture: "ui:<n>"`: all commands of one gesture are
  one undo step (`pushUndo`). When the song version changes (undo, redo, preset, agent)
  the open card reads everything it shows again (`dvSync`, `cardLoad`): the
  values, the parameter list, cables, modulation, the file of Scree and the
  samples of a sampler. A new part of the card that shows the song belongs in
  `cardLoad`. A new control type = an entry in `elementTypes`
  (op), `DV_TYPES` and `dvControl` (UI).
- **Test**: `device_view_flow` (`tests/device_view_check.js`), test project
  and guide `device-view`; `builtin_views_flow`
  (`tests/builtin_views_check.js`), test project and guide `built-in-views`;
  `idle_controls_flow` (`tests/idle_controls_check.js`), test project and
  guide `idle-controls`.

## Track presets

A track preset keeps a whole track under a name, for every project
([decision](docs/decisions/2026-12-26-track-presets.md)). Ops in
`ops/TrackPresets.cpp`:

- `saveTrackPreset {track, name?, clips?}` — default name: the track name;
  the same name (any case) replaces. Changes no song: no version, no node
  action, no undo step. A frozen track is refused.
- `listTrackPresets` — `presets [{name, type, plugins, clips, lanes, beats,
  bpm, created}]`.
- `loadTrackPreset {name, section?, clips?}` — a new track at the end; one
  collect action and one undo step. Any failure restores the state before
  (`restoreSnapshot`), also the node auto-branch would have opened.
- `deleteTrackPreset {name}`.

Storage: `<config>/track-presets/<id>/` with `preset.json` (summary, modules,
op steps), `state/<ref>.dawdpreset`, `clips.xml` and `media/`.

- **Chain:** op steps like a recipe (`captureChain` in `ops/ChainCapture.h`):
  the chain of the track and what only this track feeds. An instrument it
  shares with another track comes along as a copy of its own. Connections to
  what stays in the song (shared reverb, group, sidechain) are named in
  `leftOut`.
- **Clips:** the engine state of every clip per lane (takes, comp), so live
  chains, warp markers, loops, pitch correction and expression come along.
  Links between clips and between a comp and its takes are renewed on load.
- **Audio:** files inside the project folder are copied into `media/` and on
  load into `media/` of the target project, with their origin
  (`recordOrigins`, licence block). Files outside keep their full path.
- **Places** count in beats from the start of the section with the first
  material and land at the start of the target section. MIDI, automation and
  audio that follows the tempo fit the new tempo. Other audio keeps its speed
  (`warning`); with a comp it also keeps its distance in seconds, so the
  parts still meet.
- While it loads, the steps run as ops with `ctx.oneUndoStep`: no undo step
  and no auto-branch between them. `loadPreset` waits for the plugin, about a
  second per module.

Flow UI: "Save as preset…" in the track window; "+ Preset" below the tracks
with the target section, "With clips and automation", load and delete. Test
project and guide `track-preset`, test `track_preset_flow`.

## Mixer snapshots

The state of the mixer under a name, back in one click (2026-12-11) — for
A/B of two mixes or for the mix of a part.

- **What is in it**: per track (group tracks, no lanes; address = name)
  fader and pan at the place of the fader (`faderTrackOf`), mute and solo;
  per group fader, pan and mute; the Main fader; the level of every normal
  edge (sends and chain edges; a track end stored by name, the rest by id);
  per module dry/wet, every automatable parameter (set value, by
  `paramID`) and the settings without parameters (`pluginSettings`, e.g.
  the waves of 4OSC). Not in it: the routing itself, plugins, automation
  curves, which lane plays.
- **Data**: ops `listMixSnapshots` (name, created and counts — no values),
  `saveMixSnapshot {name}`, `recallMixSnapshot {name}`,
  `deleteMixSnapshot {name}` (`ops/MixSnapshots.cpp`, family view; save
  needs tree and edit, list and delete the tree). Stored in the project,
  not in a node: `<project>/mix-snapshots.json`, format
  `unidaw-mix-snapshots`, version 1, `snapshots [{name, created, tracks,
  groups, main, edges, modules}]`, in the order they were made. Names are
  trimmed, at most 60 characters, compared without case; saving a name that
  is there replaces that snapshot in its place (`replaced: true`). Saving
  and deleting are notes about the project like the comments on the UI: no
  version, no node action, no undo. `state.mixSnapshots` names them.
- **Recall** only sets values: a track, group, module or edge that is no
  longer there (other name, other plugin under the id, edge removed) is
  skipped and named in `skipped`; nothing is created or removed. Modules of
  a frozen chain are skipped (their sound is in the frozen audio). Mute and
  solo come back as listening aids (decision 2026-10-20). Recall is one
  process action `recallMixSnapshot {name}` (coalesced), focus `song`, a mix
  edit like a fader (`isMixEdit`: the auto-branch makes or uses
  "Song: Mix"), one undo step (`isUndoableOp`); undo brings the edit back
  as before the recall — mute and solo then follow the general undo rule.
  Reply: `applied {tracks, groups, sends, modules, parameters}` (parameters
  = values that changed), `skipped`.
- **Flow UI**: Mixer tab, bar "Snapshots" at the top: list `#mxSnapSel`,
  Recall (`#mxSnapRecall`, status line with Undo), Save… (`#mxSnapSave`,
  asks for the name, the chosen one as default) and Delete
  (`#mxSnapDelete`, asks first). Without snapshots the list says "none
  yet" and Recall/Delete are off.
- **Test**: `mixer_snapshots_flow` (error texts without change, file
  format, no version and no undo step for save, recall audible in the
  render with one node action "Song: Mix", undo/redo, skipped after a
  rename, same name replaces, delete, after treeOpen; guide via the API;
  `tests/mixer_snapshots_check.js` in headless Chromium: Save…, fader,
  Recall, Undo in the status line, Delete, phone size). Test project and
  guide `mixer-snapshots`.

## Reference songs in the project

A project holds several reference songs to compare with (2026-12-11; part 1
of the [producer agent concept](docs/producer-agent-concept.md), decision
[2026-12-11-producer-agent-goal-references-hints](docs/decisions/2026-12-11-producer-agent-goal-references-hints.md)).
Before, the Reference panel kept one file per project in the browser's
localStorage, and the agent could not see it.

- **Data**: `<project>/references.json`, format `unidaw-references`,
  version 1, `next`, `references [{id, name, file, added, grid?, parts,
  marks}]` in the order they were added. `id` is `r<N>` and never reused
  (`next` counts on, also for the marks `m<N>`); `name` is unique in the
  project without case, trimmed, at most 60 characters (default: the file
  name, " 2", " 3" … when taken). `file` is an absolute path and stays
  where it is (upload in `media/`, captured song in `<config>/references/`,
  any path) — nothing is copied. `grid {bpm, firstDownbeat, beatsPerBar}`
  (seconds of the file) comes from Tempo, `parts [{start, end, label}]`
  from Structure. Notes about the project like the comments on the UI: no
  version, no node action, no undo.
- **Ops** (`ops/References.cpp`, family session, guard `no tree`, all with
  `mutating: false`): `listReferences`; `addReference {file, name?, grid?,
  parts?}` (the same file again gives its entry with `existing: true`);
  `addReference {fromProject, name?}` (2026-12-20, global search "Use as
  reference"): the mix of another project — the current node of its song
  tree as saved, loaded only for the render (`loadEditForRender`,
  `renderEditMix`, like `bounceNode`; the open project stays as it is) to
  `references/<hash of its folder>/<folder name>.wav` in this project
  (24-bit WAV, origins recorded for the licence block), then added like a
  file; again = rendered anew, `existing: true`. The open project itself,
  a folder without a song tree and a running recording are refused. Not
  `project`: that key runs a command in another open project;
  `updateReference {reference, name?, grid?, parts?}` (`grid: null`
  removes it); `removeReference {reference}` (the file and its stems stay,
  the reply names the entry with its marks). `reference` is the id or the
  name. Every reply carries the whole list;
  each entry is given out with `missing` (file gone), `stems` (yes/no per
  stem) and `stemFiles`. The stems are not stored: they are looked up in
  the stem cache of `separateStems {file}` for the whole file
  (`<config>/stems/<file name> scnet/<stem>.wav`, four stems), so a separation
  by the UI, the agent or an earlier project counts at once.
- **Source shorthand**: every analysis op that takes `file` (`analyze`,
  `compareReference`, `detectTempo`, `detectKey`, `extractGroove`,
  `analyzeStructure`, `analyzeHarmony`, `findRepeats`, `describeVoice`,
  `describeTimbre`, `describeDrums`, `describeLayers`, `audioToMidi`,
  `addMidiFromAudio`, `separateStems`, `compareClasses`, `clipSpectrum`)
  also takes `{reference, source?}`; the ops with a reference side
  (`compareVoice`, `compareDrums`, `compareStems` pairs, `compareSeparated`,
  `matchSound`, `tuneSound`) take `reference: "<name>"` or `reference:
  {reference, source?, start?, end?}`. `executeOp` resolves it before the
  handler (`resolveReferenceShorthand` in `ops/AnalysisSource.*`): `source`
  `mix` (default) is the file, `vocals|bass|drums|other` the stem file;
  the stored grid becomes `bpm`/`firstDownbeat`/`beatsPerBar` unless the
  command gives its own (not for `detectTempo`, which measures it). Errors:
  unknown reference, reference and file together, stem not separated yet
  (names `separateStems {reference}`), unknown source, file missing, no
  project. A path in `matchSound`/`tuneSound` `reference` stays a path.
- **Marks** (2026-12-11; part 2 of the concept): a place of a reference or
  one of its stems with a note ("the drop should hit like this"), stored
  with its reference: `marks [{id, source, start, end, note, created}]`,
  sorted by start. `id` is `m<N>` from the same `next` as the references,
  unique in the project; `source` is `mix` or a stem name (the stem need
  not be separated to mark it); `start`/`end` in seconds of the file, end
  at most at the file's end (up to 50 ms behind it counts as the end);
  `note` at most 2000 characters, may be empty. Ops (same family and guard,
  `mutating: false`, no version, no undo): `setReferenceMark {reference,
  source?, start, end, note?}` adds one, `{id, source?, start?, end?,
  note?}` changes one (a mark stays with its reference);
  `deleteReferenceMark {id}` (reply with the mark and its reference — the
  UI's Undo brings it back); `addReference {…, marks?}` takes marks.
  `listReferences` gives them per reference. **Undo of a remove keeps the
  ids** (2026-12-30), because song goals name a reference and its mark by
  id: `addReference {id, …, marks [{id, …}]}` and `setReferenceMark {id,
  reference, start, end, …}` bring a removed one back under its old id, in
  its old place in the list. The id must be one the project has given out
  and no longer has; without `id` it is a new one as before. When the same
  file was added again in between, `addReference` gives that entry
  (`existing: true`, its own id). **Source shorthand with a mark**: `{reference?, mark}` (the
  reference may be left out, the mark id names it) resolves like
  `{reference, source}` with the source of the mark and its range as
  `start`/`end` — `referenceStart`/`referenceEnd` for `compareReference`
  and `compareClasses`, whose `start`/`end` are the own song; a `mark` at
  the top of a compare op with a reference side goes to that side. A source
  or range in the command wins. Errors: unknown mark, mark of another
  reference, mark and file together.
- **What the MCP text asks of agents** (`mcp/unidaw_mcp.py`, "WORK WITH
  MARKS"): save the grid once in the reference (`updateReference {grid}`),
  set one mark per place that is used again (without `source`, so
  `source` in the op picks the stem for the same range) and pass
  `{reference, source?, mark}` instead of a path, `start`/`end` and `bpm`.
  So the user sees the places of the agent in the Reference panel. The op
  list names `reference`/`mark` at every analysis op; `mcp_package_flow`
  checks it. The event log (`--log`) keeps the resolved command (`file`,
  `start`, `end`) — what an agent really sent is in its own transcript.
- **Flow UI**: Reference panel (`#refStrip`) — the list `#refPick` shows
  the references of the project by name (captures to pick from below
  them), ▶ `#refListen` plays the source (mix or stem) in its range in the
  browser, Rename… `#refRename`, Remove `#refRemove` (status line with
  Undo: brings it back with name, grid, parts, marks and their ids), Load… adds.
  Groove `#refGrooveBtn` reads the timing of source and range
  (`extractGroove`) into a card: swing, one cell per grid step
  (`.grooveslots`, line = straight grid, dot = the hits), grid and kind of
  hits (read again in the same card); Apply sends `quantizeClip {groove,
  strength}` for one MIDI clip (its `copies` follow, like Quantize) or a
  `batch` for all clips of a track (linked clips once, one `gesture`, so one
  undo step), Undo in the status line takes all of it back (`reference_groove_flow`, test project and guide
  `reference-groove`).
  Tempo and Structure write `grid` and `parts` into the project. The
  browser keeps only the view: which reference is shown
  (`dawd.ref.<project>`, its path), source and range. Without a project
  the panel works with localStorage as before. Once per project and
  browser (`dawd.refMigrated.<project>`) the references this browser kept
  for the project move in (`addReference` per file with grid and parts).
  An agent step that adds, changes or removes a reference or a mark
  reloads the list. **Marks**: Mark `#refMarkBtn` (next to the range)
  saves source and range of the panel with a note (prompt); the list
  `#refMarks` shows the marks of the shown reference (`.refmark[data-id]`):
  a click on the range chip (`.refmark-use`) makes source and range the
  panel's again, ✎ (`.refmark-note`) changes the note, Agent
  (`.refmark-agent`) opens the Agent tab with the mark as the subject of
  the next message (`#agentSubject`; `agentSend {text, context}` with
  reference, id, source, range, note and the shorthand to use), ×
  (`.refmark-del`) deletes with Undo in the status line. Remove of a
  reference and its Undo keep the marks.
- **Test**: `reference_songs_flow` (error texts without change, file
  format, no version and no undo, same file once, ids not reused,
  shorthand in `analyze`/`detectKey`/`compareReference`/`compareDrums`
  with grid and source, stem from the cache, missing file, after
  treeOpen; guide via the API; `tests/reference_songs_check.js` in
  headless Chromium: list, ▶, Rename…, Remove, Undo, reload, move from
  localStorage, phone size). Test project and guide `reference-songs`.
  `reference_marks_flow` (marks: error texts without change, file format,
  ids from the shared counter, no version and no undo, end of the file,
  shorthand with `mark` in `analyze`/`compareReference`/`compareDrums` —
  range, a given range or source wins, stem mark from the cache —,
  `addReference` with marks, after treeOpen; guide via the API;
  `tests/reference_marks_check.js` in headless Chromium: Mark, a click on a
  mark, ✎, Agent with the context in `agentSend`, ×, Undo, reload, Remove
  and Undo of the reference, phone size). Test project and guide
  `reference-marks`.

## Song marks for the agent

The user marks a place of the own song — a time range, optionally the
tracks it is about and a note ("bass too busy here") — and gives it to the
agent of the chat as the subject of the next step (2026-12-11; part 3 of
the [producer agent concept](docs/producer-agent-concept.md), section 4.3,
decision
[2026-12-11-producer-agent-goal-references-hints](docs/decisions/2026-12-11-producer-agent-goal-references-hints.md)).

- **Data**: in the edit, `DAWDSONGMARKS {next}` with one `SONGMARK {id,
  start, end, tracks (JSON list of names), note, kind, created}` per mark
  (`EngineHelpers` — `sortedSongMarks`, `addSongMark`, `describeSongMark`
  …). So a mark is per node, comes back with undo and moves with the time
  helpers (section "Sections as time ranges"). Ids `sm<N>` count up per
  edit (`next`; undo can give an id again). `tracks` holds the names of
  group tracks (a lane counts as its track); `renameTrack` renames them in
  the marks. A bounce node starts without marks.
- **Ops** (family section, guard edit, blocked while recording):
  `addSongMark {start, end | section, tracks?, note?, kind?}`,
  `updateSongMark {id, start?, end? | section?, tracks?, note?, kind?}`,
  `deleteSongMark {id}`; `state.songMarks [{id, start, end, length, tracks,
  note, kind, sections, bar, beat, endBar, endBeat, created}]` by start.
  `kind` is `note` (default) or `redo` (for the take rating, a later part).
  The range lies in the song, end after start; note at most 2000
  characters (trimmed). Error texts: "start and end (seconds) or section
  needed", "give start/end or section, not both", "no such section: X",
  "end must lie after start", "the range must lie in the song (0..X s)",
  "tracks must be a list of track names", "no such track: X", "note too
  long: at most 2000 characters", "kind must be note or redo", "no such
  song mark: X", "nothing to update (start, end, section, tracks, note or
  kind)".
- **No node action, one undo step each**: a note changes no sound, so the
  ops are not in `actionKindOf` (the auto-branch makes no node), but they
  are in `isUndoableOp`. A change of the chat agent names the mark
  (`songMark` in its change; the Flow UI lights the band).
- **Flow UI**: row "Marks" under the sections (`#songMarkRow`): one band
  per mark (`.smband[data-id]`, red for `redo`), `+ Mark` (`#songMarkBtn`)
  marks the ruler selection (Shift+drag) or else the selected section, with
  the selected track. A click on a band opens its card (`#smNote`, track
  boxes, "Redo here", Delete `#smDelBtn` with Undo in the status line, Save
  `#smSaveBtn`, Give to agent `#smAgentBtn`). Give to agent saves, opens the
  Agent tab, starts the agent CLI if it does not run and shows "Subject:
  song mark …" above the input (`#agentSubject`, × drops it); the next
  message goes with `agentSend {text, context: "Song mark sm<N>: <start>–<end>
  s (bar a to bar b, section …); tracks …; note: … (state {only:
  ["songMarks"]} has it)"}`, then the subject is gone. Guide place
  `song-mark`.
- **Test**: `song_marks_flow` (own instance with the stub "claude": error
  texts without change, no node and no node action, undo/redo per op,
  insert/delete/duplicate/move sections take the marks along, renameTrack,
  treeOpen; the stub reads the mark from the context with `state {only:
  ["songMarks"]}`, a change of the agent names the mark, agentUndo; test
  project and guide walked via the API; `tests/song_marks_check.js` in
  headless Chromium: band, + Mark on the Chorus, card, Save, Give to agent,
  Send with the context, Delete and Undo, phone size). Test project and
  guide `song-marks`.

## Subsections

A section can hold named finer parts, nested up to 3 levels deep, so user
and agent can name exactly the part they mean (2026-12-20, decision
[2026-12-20-subsections-in-sections](docs/decisions/2026-12-20-subsections-in-sections.md)).

- **Data**: in the edit, `DAWDSUBSECTIONS` with one `SUBSECTION {name,
  start, end}` per subsection (`EngineHelpers` — `sortedSubsections`,
  `addSubsection`, `describeSubsection`, `namedRange`). Level, parent and
  section are derived from the containment by `sortedSubsections` (sorted
  by start, the longer one first, equal ranges: the older one outer) —
  nothing to keep up when the time helpers move them (section "Sections as
  time ranges").
- **Rules** (checked by the ops, `maxSubsectionLevel` = 3): a subsection
  lies inside one section; two subsections lie beside each other or one
  inside the other; at most 3 levels; the name is unique among sections and
  subsections (`addSection`, `updateSection` label and `duplicateSection`
  refuse a subsection's name).
- **Ops** (family section, guard edit, blocked while recording):
  `addSubsection {name?, start, end | in, bar?, bars?}` (name defaults to
  "Part N"; `in` = the section or subsection it counts in, `bar` from 1,
  `bars` whole bars, default to the end of `in`), `updateSubsection {name,
  newName?, start?, end? | in?, bar?, bars?}`, `deleteSubsection {name}` (the
  inner ones move up a level). Node actions like the markers: add/update
  collect (update coalesced per name), delete process; focus song, label
  "Song: Arrangement"; undoable. `state.subsections [{name, start, end,
  length, level, parent, section, bar, beat, endBar, endBeat}]`. A change
  of the chat agent names it (`subsection`; the UI lights the band). Error
  texts: "start and end (seconds) or in/bar/bars needed", "give start/end
  or in/bar/bars, not both", "bar/bars need in (the section or subsection
  they count in)", "no such section: X", "bar and bars count whole bars
  (bar from 1)", "bar N + M bars does not fit in X", "end must lie after
  start", "a subsection must lie inside one section", "subsections must
  not overlap: X (one must lie inside the other or beside it)",
  "subsections nest at most 3 levels deep", "a section has that name: X",
  "subsection exists: X", "no such subsection: X", "nothing to update
  (newName, start, end or in/bar/bars)", "newName must not be empty"; in
  the section ops "a subsection has that name: X".
- **Name as a range**: `namedRange` (a section first, then a subsection)
  serves `loop {section}`, the range of `render` and the analysis ops
  (`ops/Processing.cpp`) and `addSongMark`/`updateSongMark {section}`.
  `loop` refuses times (`start`, `end`, `length`, also in beats): a free
  range is a subsection first, so the timeline shows what loops.
  Section-only stay the ops that change the structure or put material into
  a section.
- **Flow UI**: row "Subsections" under the sections (`#subsecRow`, shown
  only when the song has subsections — `applyNodeUi`, so a song without
  them keeps its layout), one 24 px strip per level (`--sublevels`), bands
  `.subsec[data-name][data-level]` in the colour of their section. `+ Sub`
  (`#subsecBtn`, in the label of the Sections row) makes the ruler
  selection (Shift+drag, cut to its section) a subsection;
  a click selects it and sets the loop range (`loop {section}`), a
  double-click opens the card (`#subNameInput`, Save `#subSaveBtn` =
  rename, Delete `#subDelBtn` with Undo in the status line). Guide places
  `subsection-add` and `section {section}` (a section or subsection by
  name: `{section}` in a place is filled like `{track}` and checked with
  `namedRange`).
- **Test**: `subsections_flow` (API: levels, error texts without change,
  name as a range in loop/song mark/render, node actions, undo/redo,
  delete moves the inner ones up, section edits take them along, treeOpen,
  guide place, test project and guide walked via the API;
  `tests/subsections_check.js` in headless Chromium: strips per level,
  click loops, Shift+drag and + Sub, double-click renames, Delete and
  Undo, phone size). Test project and guide `subsections`.

## Song goal in the project

What the song should become, written down by the user or the agent
(2026-12-11; part 4 of the [producer agent concept](docs/producer-agent-concept.md),
decision [2026-12-11-producer-agent-goal-references-hints](docs/decisions/2026-12-11-producer-agent-goal-references-hints.md)).
Assessing the distance to the goal with next steps (`measureGoal`,
`saveAssessment`, "Assess") is part 5 (2026-12-12, below).

- **Data**: `<project>/song-goal.json`, format `unidaw-song-goal`,
  version 1, `next`, `summary` (at most 1000 characters, may be empty),
  `points [{id, text, measure?, created}]` in the order they were added,
  `assessments` (the last 20 from `saveAssessment`, oldest first).
  `id` is `g<N>` and never reused; `text` is one line, trimmed, at most 300
  characters. A note about the project like the references: no version,
  no node action, no undo.
- **measure** says how unidaw measures a point: `{op, against?, on?,
  metrics, target?, tolerance?}`. `op` is one of `analyze`, `compareReference`,
  `compareVoice`, `compareDrums`, `describeVoice`, `describeTimbre`,
  `describeDrums`; `against` is `{reference, mark?, source?}` (reference by
  name or id, stored as id so a rename keeps it; `mark` must be one of the
  reference's marks; `source` mix or a stem) or `{section}`; `on`
  `{section?, track?}` is where in the song (names, checked when the point
  is measured — sections and tracks are per node); `metrics` 1..12 names
  (letters, digits, `.`, `_`; doubles dropped), `tolerance {metric: number
  > 0}` only for those metrics; `target {metric: number}` is a fixed value
  for the song alone (−14 LUFS, 2026-12-30), only with `analyze` and the
  describe ops and not together with `against`. A point without `measure` is
  judged by the agent.
- **`goalMetrics`** lists what can be measured: `ops [{op, target (true:
  works with a fixed target), metrics [{name, label, unit, tolerance}]}]`
  (`metricsOf`, `ops/SongGoal.cpp`; no project needed). `tolerance` is a value
  to start with. The list is a choice: `setGoalPoint` takes any other number of
  the reply by its path too. A new entry must be a path of the op's reply
  (`goal_target_flow` measures the ones of `analyze`).
- **Ops** (`ops/SongGoal.cpp`, family session, guard `no tree`, all with
  `mutating: false`): `songGoal`; `setSongGoal {summary}` (`""` clears);
  `setGoalPoint {text, measure?}` adds a point, `setGoalPoint {id, text?,
  measure?}` changes one (`measure: null` removes it, `created` stays);
  `deleteGoalPoint {id}`. Every reply carries `summary`, `points` and
  `assessments`; the ops on a point also `point` (the new, changed or
  deleted one).
- **Flow UI**: component `goal` "Song goal" (`#goalStrip`, View menu → +
  Song goal; not in the default arrangement). Summary `#goalSummary`
  (saved when the field is left), the points `#goalPoints` (`li` with
  `data-point`; per point its id, text, the measure in words and the
  buttons `data-act` `edit` (Edit…, prompt), `measure` (Measure…) and
  `delete` (Delete, status line with Undo: adds it again — a new id)), the
  new point `#goalNew` (Enter) with `#goalAddBtn`. Measure… opens the form
  `#goalMeasure` under the point: op, against (`nothing` or a reference
  of the project; a mark or section the agent set stays), source, section
  (`the whole song` or a section) and the metrics `#goalMetricRows`: a row
  (`.gmrow`) per metric with a list from `goalMetrics` (`.gmname`), the
  target (`.gmtarget`, only with `nothing`; needed there), the tolerance
  (`.gmtol`), the unit and ×, `#goalMetricAdd` "+ Metric". `nothing` turns a
  compare op into the one that measures the song alone
  (`compareReference` → `analyze`); another op keeps the rows it also has.
  Save, No measure (`measure: null`), Cancel. The head line counts points and
  measured ones. The panel loads the goal when a project opens and when an
  agent step ran `setSongGoal`, `setGoalPoint` or `deleteGoalPoint`; guide
  place `song-goal`.
- **Test**: `song_goal_flow` (error texts without change, file format, no
  version and no undo, ids not reused, measure with the reference by id
  across a rename, `null` removes, assessments kept, after treeOpen; guide
  via the API; `tests/song_goal_check.js` in headless Chromium: summary,
  Enter, Edit…, Measure…, Delete, Undo, reload, phone size). Test project
  and guide `song-goal`.

**Assessing the distance to the goal** (part 5, 2026-12-12): unidaw
measures, the agent judges and names the next steps.

- **`measureGoal {points?}`** (ids; without: all points) starts a job
  (`jobStatus`, kind `measureGoal`) in steps on the message thread like
  `matchSound`: one goal point per step, commands run in between. A point
  runs its measure through `executeOp` (so the reference shorthand and the
  guards apply): `on` becomes `section`/`track` of the command; `against`
  a reference goes into the command of `compareReference` (top level) or
  `compareVoice`/`compareDrums` (`reference: {…}`); for `analyze` and the
  describe ops the op runs a second time on the other side (reference or
  `{section, track}`) and the metric is song − other (`values {metric:
  [song, other]}`); with `target` it is song − target (`values {metric:
  [song, target]}`), for `compareVoice`/`compareDrums` a number both sides
  have is yours − reference (`legato`, `kick.hits`). A metric is a path into the reply (`lufs`,
  `dynamics.crestDb`, `bands.3`; a band `{hz, db}` gives its db), for the
  compare ops looked up under `diff` first. `status`: `met` (every metric
  within its tolerance), `close` (within twice), `far`, `unknown` with a
  `note` (no measure, the op's error, an unknown metric — the note lists
  the numbers the op gives —, no value for a listed metric (silence, no
  notes), nothing to compare with, no tolerance,
  compareReference against a section). Result: `{project, version, node,
  songVersion, measured, points [{id, op, status, metrics?, values?,
  note?}]}`. A song change (`songVersion`) or another project while it runs
  fails the job ("the song changed while measuring: run measureGoal
  again"). Read-only.
- **`songVersion`** (`state`, `measureGoal`, assessments): a random text that
  names the state of the song; two equal ones are the same song. Every
  successful op that changes the song replaces it; play, loop, monitor, the
  renders, mute/solo, notes on the tree and settings do not (`changesSong`,
  `OpRegistry.cpp`). It is the property `dawdSongVersion` of the edit, so it
  is in the node file: a restart keeps it (`version` counts from 0 again), a
  branch copies it, `treeCheckout`, undo and redo bring back the one of that
  state. A node without a change since older versions of unidaw answers
  `node-<id>`. An assessment without a `songVersion` of this kind counts as
  old until the next Assess.
- **`saveAssessment {points?: [{id, status?, note?}], next?: [{text,
  point?}]}`** (at least one entry; `note` at most 500 characters, at most
  10 steps of one line) appends `{at, version, songVersion, node, by: "agent",
  points, next}` to `assessments` and keeps the last 20. `points` holds every goal
  point: the given status or the measured one (else `unknown`), the
  metrics of the newest `measureGoal` of this project and song version, the
  given note or the measured one. Without such a measurement the reply
  says so (`note`). No version, no undo.
- **Agent**: the system prompt (`ops/Agent.cpp`) says how to assess:
  `measureGoal`, wait with `jobStatus`, judge every point, store it with
  one to three next steps.
- **Flow UI**: `#goalAssessBtn` "Assess" in the head of the panel sends
  "Assess the song against the goal" to the agent of the chat (started
  first if needed); Do it (`#goalNext [data-act="do"]`) sends the text of a
  next step with the context "Next step of the last assessment for goal
  point …". The panel follows that step itself (`goalWatch`: `agentStatus`
  until the step ends, then `refresh` and `loadGoal`; the chat polls only
  while its tab is shown) and reloads after an agent step ran
  `saveAssessment`. From the click until that step ends a spinner
  `#goalBusy` ("Assessing…" or "Agent works on the step…") stands in for
  Assess and every Do it (`goalBusyKind`, `goalBusyUi`). The newest assessment shows per point a status badge
  (`.gstatus[data-status]`) and a line with the distances, their tolerance
  and the note (`.gresult`), `#goalAssessed` the time and the count per
  status — with "the song changed since" (class `old`) when
  `songVersion` is another one —, and `#goalNext` the next steps. Guide place
  `goal-assess`.
- **Test**: `goal_assess_flow` (own instance with the stub "claude": error
  texts without change, the job and its statuses on the test project,
  points picks, a song change fails the job, saveAssessment without a
  measurement, the guide through the agent — Assess, Do it, Assess again —,
  the last 20, notes of the measures that cannot judge, after treeOpen;
  `tests/goal_assess_check.js` in headless Chromium: Assess, statuses,
  results, play and render leave the line alone, Do it, "the song changed
  since", Assess again, phone size; after a restart of unidaw the line is
  current for the same song and old after a change).
  Test project and guide `goal-assess` (the reference is the song before
  the Lead fader went down 12 dB; Main is at −10 dB so the reference file
  does not clip — a clipped reference changes peak and crest against the
  float mix).

**Hints of unidaw and Speak up** (part 8, 2026-12-14; concept section 6):
unidaw measures the goal by itself and says when a status changes.

- **Switches** in `song-goal.json`: `hints` (default `true`) and
  `speakUp` (default `false`); `setSongGoal {summary?, hints?, speakUp?}`
  sets them (at least one key; "hints is true or false"). Every goal reply
  carries both; `songGoal` also `speakUpTurns {used, max: 20, gapSec,
  waitSec, last? {turn, durationMs?, tokens?}}`.
- **Watcher** `GoalHints` (`ops/SongGoal.cpp`, a 250 ms timer on the
  message thread, `startGoalHints` at the start, member `goalHints` of the
  context; state per open project, reset when the project changes —
  so the commands of a test project are no trigger). Triggers: (1) the
  transport stopped after a section was played to its end (start before
  its end, the furthest position within 0.5 s of it; not after a record —
  the take check covers it): the points whose `measure.on.section` is
  that section; (2) `UNIDAW_HINT_QUIET_SEC` (default 60) without a song
  change after a change of the user: every undo step of `executeOp` calls
  `goalHintsChange` — a user op with its `chatChange` (track, section …),
  an op of the agent only resets the clock; the points the changes touch
  (not when both name another track or section); (3) `setGoalPoint` of the
  user (not of the agent: it measures itself) with a new or changed
  `measure`: that point, always shown. The check runs `measureGoal
  {points}` through `executeOp` — never while playing or recording or
  while the agent is busy, one at a time; play, record or a busy agent
  cancel it (its points come back), a song change fails it (they come
  back too). A point gets a hint when its status differs from its last
  hint and — except trigger (3) — is not `unknown` and differs from the
  newest assessment. Hints off: no check.
- **Hint event** (`deliverHint`, `AgentCli::hint`): `{kind: "goal",
  trigger (played, quiet, measure; comma separated), ok, points [{id,
  text, status, was?, metrics, note?}], text, ask}` — "Goal check after
  playing Chorus: g1 "Chorus as loud as Club mix" is far: lufs -5.2 (±1)."
  (also "after your changes", "of the new measure", "is met now (was
  far)"; with a target "lufs -20, target -14 (±1)"; a point that stays
  unknown says why). `ask` is the message for the agent (take hints carry theirs).
  Every hint, also of a take, carries `project` (folder of its song).
- **Speak up** (`deliverHint`, also for take hints): with `speakUp` on
  the hint goes to the agent as `agentSend {text: ask, context: "Hint:
  <text>"}` — only while the chat runs and the agent is idle, at most one
  turn per `UNIDAW_SPEAKUP_GAP_SEC` (default 120) and 20 per session
  (while unidaw runs). The event carries `speakUp`: `sent` (with
  `sentTurn`, `sentMessage`) or why it waits ("the chat is not started", "the agent is
  busy", "one automatic turn per 120 s: next in 80 s", "20 automatic turns
  in this session"). The system prompt says how to answer a "Hint:"
  context (one or two sentences, change only when asked).
- **Cost of a turn**: the `done` event carries `durationMs` and `tokens
  {input, cacheRead, cacheWrite, output}` when the CLI reports them
  (Claude Code: `duration_ms`, `usage` of its result event). Measured on
  the test project with Claude Code (2026-12-14): an automatic turn took
  3.4–5.4 s and 26–31k tokens read from the cache, 2.3–2.5k written to
  it, 230–500 output — the limits stay at one per 2 minutes and 20 per
  session.
- **Flow UI**: in the Song goal panel `#goalHintRow` with the check boxes
  `#goalHints` "Hints" and `#goalSpeakUp` "Speak up" (greyed out with
  Hints off) and `#goalSpeakInfo` ("1 of 20 turns this session · next in
  80 s · last 4 s, 32.1k tokens"). `position` carries `hintSeq` (seq of
  the last hint): when it changes the UI fetches the chat (`agentPoll`,
  also with the Agent tab closed); a new goal hint shows in the status
  line with Ask the producer (`e.ask` with the context "Hint: …"), a sent
  one says "Sent to the producer (Speak up)" instead and the UI follows
  the agent's turn (`goalWatch`). Guide place `goal-hints`. The chat goes on
  across projects, a hint shows only with its own (`hintsOfProject`: hidden
  in the chat, gone from the status line). `agentStatus` carries `hintSeq`
  and `project` too: whichever of `agentStatus` and `position` comes first
  after a page load says which hints are old (no status line for them).
- **Test**: `goal_hints_flow` (own instance with the stub "claude",
  quiet 2 s, gap 30 s: error texts without change, no hint after opening,
  played to the end → far — headless skip —, the same status twice no
  hint, quiet → met, never while playing, changes and measures of the
  agent no trigger, Speak up sends with cost in the `done` event and in
  `speakUpTurns`, gap and chat not started hold it, a new and a changed
  measure, Hints off, after treeOpen; the guide via the API;
  `tests/goal_hints_check.js` in headless Chromium on a fresh instance:
  hint with the Agent tab closed in the status line and the chat, Speak
  up, the turn counter with its cost, Hints off, phone size, another
  project and back, each with a reload that reads the chat before the first
  position, Dismiss and a reload). Test project and guide `goal-hints`.

## Decisions in the project

What is fixed in the song, one line each ("Vocals stay dry"), written down by
the user or the agent (2026-12-25, decision
[2026-12-25-decisions-in-the-project](docs/decisions/2026-12-25-decisions-in-the-project.md)).
The song goal says where the song should go, a decision what must not change.

- **Data**: `<project>/decisions.json`, format `unidaw-decisions`, version 1,
  `next`, `decisions [{id, text, created}]` (at most 50). `id` is `d<N>` and
  never reused; `text` is one line, trimmed, at most 300 characters, the same
  text only once (without case). A note about the project like the song goal:
  no version, no node action, no undo.
- **Ops** (`ops/Decisions.cpp`, family session, guard `no tree`,
  `mutating: false`): `listDecisions`, `setDecision {text}` (new) or `{id,
  text}` (change), `deleteDecision {id}`. Every reply carries `decisions` and
  `seq`, the last two also `decision` (the new, changed or deleted one).
  `state.decisions [{id, text}]`; `position.decisionSeq` counts changes, so
  every open window follows the agent and the other windows.
- **Agent chat**: every message to the CLI goes through `sendToAgent`
  (`ops/Agent.cpp`: `agentSend`, `sendUiComments`, Speak up). It puts the
  decisions in front of the message when the running chat does not know them
  yet (`decisionsForAgent`, last block in `ctx.agentDecisions`): with the first
  message of a chat, after a change and when another project is open — a
  project without decisions says that the earlier ones do not apply. The
  `user` event carries the block as `notes`. The system prompt says how to
  work with them: keep to them, ask before going against one, write down what
  the user settles, only suggest own ones. unidaw checks no op against them.
- **Flow UI**: component `decisions` "Decisions" (`#decStrip`, View menu → +
  Decisions; not in the default arrangement): list `#decList` (`li` with
  `data-decision`, buttons `data-act` `edit` (prompt) and `delete` (Undo in
  the status line adds it again with a new id)), new one `#decNew` (Enter)
  with `#decAddBtn`; guide place `decisions`. The chat shows "Sent along:
  decisions d1, d2" under the message (`.anotes`, tooltip with the text).
- **Test**: `decisions_flow` (own instance with the stub "claude": ops, error
  texts, guide, what goes along with which message, other project, new chat,
  restart; `tests/decisions_check.js` in headless Chromium: panel in two
  windows, chat, reload, phone size). Test project and guide `decisions`.

## Comments on the UI

A user marks a panel of the Flow UI (or a spot in it) and writes a
comment — "a zoom is missing here" (2026-12-09). For every user, not only
for development.

- **Address**: the component id of the layout model (`COMPONENTS` in
  `flow.html`, `docs/ui-konzept-v0-3.md`) and optional the spot as `x`/`y`,
  fractions (0…1) of the component's root — never a DOM path, so a mark
  stays right when the layout moves the panel or the window has another
  size. Without `x`/`y` the comment is about the whole panel. Routing and
  Mixer share their root: the open one counts. An unknown id is an error
  that names the valid ones, also in `writeUiTodo` and `updateUiTodo`; the
  list `components` in `ops/UiComments.cpp` repeats the ids of `COMPONENTS`.
- **Data**: ops `listUiComments`, `setUiComment {component, x?, y?, text}`
  (new) or `{id, text?, component?, x?, y?}` (change; `x`/`y` null = whole
  panel), `deleteUiComment {id}` (`ops/UiComments.cpp`, family session,
  guard `no tree`). Stored in the project: `<project>/ui-comments.json`,
  format `unidaw-ui-comments`, version 1, `next` (ids are never reused),
  `comments [{id, component, x?, y?, text, created, updated?}]`; replies
  add `number` (1, 2, 3 … in the order of the ids — what the marks show)
  and `seq`. `position.uiCommentSeq` counts changes, so every open window
  follows a comment from another window or the agent.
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
  mode. The list is loaded when a project opens and when
  `position.uiCommentSeq` changes; a text being edited stays.
- **Test**: `ui_comments_flow` (error texts without change, spot rounded,
  edit keeps the spot, ids not reused, file format, no version and no undo
  step, after treeOpen; guide via the API; `tests/ui_comments_check.js` in
  headless Chromium: a click on the clip asks for a comment and selects
  nothing, mark on the spot, second in Routing, Edit/Delete/Undo, same spot
  after a reload, a hidden panel shown from the list, Esc gives the
  timeline back, a comment made, changed and deleted elsewhere shows by
  itself, phone size). Test project and guide `ui-comments`.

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
  the comments `sent` (time) and `sentTurn` (step of the chat; missing when
  the message waited for the working agent, reply `waiting: true`). Errors
  without change: no agent running, no comments, all sent, unknown id.
  Screenshots of the spot are not sent.
- **Write**: the agent calls `writeUiTodo {title, description, done,
  component?, comments?}` once per issue (several comments on the same
  issue = one todo). It writes `<folder>/<YYYY-MM-DD>-<slug>.md` (slug from
  the title: a-z, 0-9, `-`, at most 60 characters; `-2`, `-3` … when the
  name exists) and adds the file name to `todos` of the comments it
  covers. Title one line (120 characters), description and done required.
- **List, change, delete** (2026-12-20): writing the same title again
  makes a second file (`-2`), so the agent keeps its todos up to date with
  three more ops (family session, guard `no tree`). They touch only files
  with `source: unidaw-ui-comments` in the todo folder; any other file is
  left out of the list and refused by name ("not a todo from comments on
  the UI").
  - `listUiTodos` — `todos: [{file, title, status, created, updated?,
    component?, comments, description, done}]` sorted by file name, and
    `folder`. Read-only.
  - `updateUiTodo {file, title?, description?, done?, component?,
    comments?}` — changes only the given fields in place: the file name
    stays, other fields of the front matter and own sections (a `## Notes`
    written by hand) stay; `component` `""`/null removes it; `comments`
    replaces the list, and afterwards exactly these comments name the file
    in `todos`. Sets `updated: <YYYY-MM-DD>`. Reply: `file`, `path`,
    `todo` (the list entry), `comments`.
  - `deleteUiTodo {file}` — deletes the file; no comment names it in
    `todos` any more. Reply: `file`, `path`, `todo` (as it was), `comments`.
  - `file` is a plain name in the todo folder ending in `.md`. Errors
    without change: file missing, invalid file, unknown todo, not a todo
    from comments on the UI, nothing to change, and the field errors of
    `writeUiTodo`.
  - The message of `sendUiComments` tells the agent to change an existing
    todo of the same issue (`listUiTodos`) instead of writing a second one.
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

  `updated: <YYYY-MM-DD>` comes in front of `source` after an
  `updateUiTodo`. unidaw changes only the files it wrote, and only through
  `updateUiTodo`/`deleteUiTodo`.
- None of these ops changes the song: no version, no node action, no
  undo (the files belong to the user).
- **Flow UI**: "Send to agent" (`#cmtSendBtn`) in the head of the comment
  list starts the agent if it does not run, sends the comments not sent
  yet and opens the Agent tab. The chat shows the message, every
  `writeUiTodo` call and after it a line "Todo written: <file>" (title:
  the full path) — "Todo updated: <file>" after `updateUiTodo`, "Todo
  deleted: <file>" after `deleteUiTodo`; when the step ends the list reloads and shows "sent ·
  todo: <files>" under each comment. Settings → Agent: field "Todo folder"
  (`#todoFolder`) and the folder it writes to.
- **Test**: `ui_comment_todos_flow` (own instance with the stub agent CLI:
  message and context, two todos from three comments, file format, the
  comments name their files, `-2` for the same title, listUiTodos leaves a
  file of the user out, the agent changes a todo in place and deletes the
  duplicate — the comment forgets it —, an own section survives an update,
  error texts of both ops without change, folder absolute /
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
  `recipe`, `view`, `project`; `scope` is one kind or a list (a component searches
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
  `recipeKind`), `listViews`, `findProjects {query}` (project hits carry
  every field of it). `plugin` (id or name of a module) narrows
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
  dialogs, "Show <component>" from `COMPONENTS`, and one command per device
  or function in the settings — "Mackie Control settings", "OSC settings",
  "MIDI sync settings" (also MTC, MIDI clock) … —: `settingsAt` opens the
  dialog at its rows with the focus in the first field; "MIDI learn" opens
  the automation lane of the selected track) are matched in the page
  at once, the rest comes from `search` 150 ms after typing. Enter runs
  the hit through its op: track and clip are selected like a click (the
  clip sets the play cursor and scrolls into view), an effect goes to the
  end of the chain of the track clicked last, audio or MIDI
  (`addPlugin {track}`; a MIDI effect in front of the instrument,
  `at: chain`), an instrument to the selected MIDI track; without a track the
  plugin is added unwired, a preset loads (`loadPreset` with `load`), a sample
  goes onto the selected audio track at the cursor as a new lane
  (`addClip`, like a drop; Shift+Enter or ▶ only listens), a recipe is
  applied (`applyRecipeUi`), a view shown (`switchView`), an op asks for
  its parameters as JSON in the same field and runs (Esc goes back to the
  hits), a node is continued (`treeCheckout`, like a click on it), a
  project is opened (`openProject`, like the folder dialog: `treeOpen
  {dir, keepOpen}`, an open one is switched to) — Shift+Enter or its
  button "Use as reference" renders its mix as a reference of the open
  song (`addReference {fromProject}`, the Reference panel shows it).
  While the project folders are still walked the palette asks once more
  after a second. `openPalette(scope)` opens it narrowed to one kind;
  without a scope it always starts on All — the chip of the last search does
  not stay on. Without a hit the footer names the chip that is on ("Nothing
  found in Commands — the chip All searches everywhere …").
- **Projects on this computer** (2026-12-20): `findProjects {query?,
  limit?}` (`ops/Projects.cpp`, family tree, no guard, read-only) — a
  project is a folder with `tree.json`. A thread of its own walks the
  home folder (hidden folders and directory links left out) and keeps the
  list; a query after 30 s starts the next walk and answers from the last
  one meanwhile, the very first one waits up to a second for it, then
  answers with `indexing: true`. The open projects (active and parked)
  always count. Hit: `name` (folder name), `dir`, `folder`, `modified`
  (newer of `tree.json` and the folder, ISO 8601), `open`, `active`;
  every word of the query in the name, a name that starts with the query
  first, then the newest. Projects outside the home folder are found only
  while open.
- **Search in components** (2026-12-08): the components have no search of
  their own. Pickers open the palette in their scope with
  `openPalette(scope, {title, params, run})` — the head says "Search ·
  <title>", `params` (`plugin`, `filter`) go along with `search`, and
  Enter does what the component does (`run`); another chip, e.g. All,
  leaves the component and searches globally. The song tree (magnifier
  `#treeSearchBtn` → scope node), every plugin list (entry "⌕ Search
  plugins…" of `pluginPicker`, e.g. `#addPluginSel`) and the effect list
  of a clip ("⌕ Search effects…", filter class audioFx →
  `addClipPlugin`). The components with a list of their own call
  `search` with their scope and show its hits: the instrument list of a
  MIDI track (field `#instrQuery`, filter class instrument →
  `createTrack` or `pickInstrument`; it takes every typed key while the
  list is open, so no shortcut runs), presets of a module (scope preset,
  `plugin` = the module; without words the whole list of `findPresets`),
  the sampler library (scope sample) and the recipe catalogue (scope
  recipe, its filters as `filter`; without words `findRecipes` lists the
  catalogue); a magnifier next to the field (`searchBtn`,
  `#instrSearchBtn`, `#recipeSearchBtn`) opens the palette with the same
  words, narrowed to the component's kind (presets of that module); the
  chip All searches everywhere. Search by sound (≈, CLAP text or a
  similar file) is no word search and stays with `findPresets {text}`
  and `findSamples {text|like}`.
- **Plugin preview** (2026-12-18): `previewPlugin {name, format?, uid?,
  class?, preset?, track?, start?, seconds?}` (`ops/PluginPreview.cpp`, family
  processing, guard edit, read-only — no node action, no undo step, the
  song is not touched) renders the plugin in a throwaway edit
  (`Edit::createSingleTrackEdit`, like `matchSound`) to a 16-bit WAV in the
  temp folder. An instrument plays a fixed phrase (two chords and a rising
  line, 120 BPM, 4 s + 1.5 s tail; if that is silent, a GM drum pattern),
  normalised to -1 dBFS peak. `preset` (as `loadPreset` takes it) loads into
  the throwaway copy first. A MIDI effect plays the phrase into a 4OSC
  behind it. An audio effect gets the track `track` from `start` for
  `seconds` (default 4, 1..10; rendered like a stem with `renderMixRange`,
  without the master chain) or, without a track or where the track is
  silent (`note`), the example (4OSC chords and the Drum Kit, 4 s); the
  reply has `dry` next to `file`, both with the same gain and only lowered,
  so the level change of the effect stays. Reply: `file`, `class`,
  `source` (phrase | drums | track | example), `seconds`, `peakDb`,
  `gainDb`, `dry`/`dryPeakDb`, `track`/`start`, `note`. The next preview
  deletes the files of the one before. Flow UI: ▶ (`.pprev`) on every
  plugin hit of the palette — also in the plugin lists through "⌕ Search
  plugins…" — or Shift+Enter; an effect takes the selected track
  (`chosenTrack`) from the playhead; the browser plays `file` through
  `GET /audio`, the palette stays open, Enter still adds the plugin. Test
  project `plugin-preview` with its guide. Decision
  `docs/decisions/2026-12-18-plugin-preview-material.md`.
- **Asking the agent** (2026-12-08): with words there is always the hit
  "Ask the agent" (group Agent) — first when nothing else is found, else
  last; Ctrl+Enter asks at once. While the search runs ("searching …") the
  hit is not there: Enter then waits and runs the first hit when it comes
  (`paletteEnter`; typing on or closing forgets it), and without a hit
  nothing runs — the agent needs another Enter. It goes to the agent of the Agent tab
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
  `settings_search_flow` (`tests/settings_search_check.js`: the words of
  each device or function open the settings at its rows, phone size).
  Test project and guide `global-search`. `component_search_flow` (nodes,
  plugin/filter, error texts, each component kind against its op, guide
  via the API; `tests/component_search_check.js`: each component shows
  the hits of the global search with its scope, Enter does the
  component's action, chip All, magnifier, phone). Test project and guide
  `component-search`.
  `search_agent_flow` (stub CLI:
  context before the text, apart in the event, guide step only with
  context, busy; `tests/search_agent_check.js`: agent first without hits,
  last with hits, Enter before the hits, answer and change in the palette, marks, Undo this step,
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

**A slower tempo cuts off no notes** (2026-12-30, decision
`docs/decisions/2026-12-30-slower-tempo-keeps-the-notes.md`): at a slower
tempo fewer beats fit into the seconds of a section. Every section op and
`treeCompact` therefore takes the beats of all sections before the change
(`sectionBeats`) and ends with `settleTempos` instead of
`applySectionTempos`. If a MIDI note of a clip would be cut off, the slower
sections under that clip get longer until they have their old beats again:
time is inserted at their end (`insertTime`; after a moved border where the
part that changed hands ends, see below), MIDI clips and audio clips that
follow the tempo move and grow on their beats (in one piece, also across a
border), other audio, automation, markers, song marks and subsections keep
their seconds. The offset of trimmed MIDI clips stays in beats too. Where all
notes fit and at a faster tempo the seconds stay. The reply carries
`lengthened: [names]`. `length`/`bars` in the same `updateSection` count after
that. `duplicateSection` writes an inherited tempo into the copy when its new
place would change it, and into the section behind it. A border between two
sections (`updateSection {start}`) goes through `moveSectionBorder`: the part
that changes hands keeps the tempo it had as a slice of its new section
(`SectionBeats::slices`), so `settleTempos` sees that it got slower. Time goes
in at the end of that part — the rest of the section, which did not get
slower, moves right in one piece. Under a ramp the whole section counts as one
part; if the ramp holds all beats anyway, only the clips move onto them. That is
also how `updateSection {length}` keeps the notes of a rising ramp, which over
more time rises more slowly. Shorter by `{length}` or `{bars}` goes through
`shortenSection`: over less time a falling ramp falls faster, so the clips move
onto their beats if a note would be cut off. The given length counts
(`fixedLength` of `settleTempos`): what lies behind the beats that are left is
cut off, a clip that begins there goes. A new
op that changes section tempos uses the same pair. Tests:
`section_tempo_notes_flow`, `section_border_notes_flow`,
`section_ramp_length_flow`, `section_ramp_shorten_flow`.

**Tempo curve of a recording** (2026-12-26): `detectTempo` also follows a
tempo that changes (`analysis::detectTempoCurve`, `source/MusicAnalysis.cpp`).
Tempo over time from the autocorrelation of the onsets in 8-s windows, each
also stretched as if the tempo rose or fell inside it; beats along that path;
time warped so that they are even, on which `detectTempo` then finds beat
phase, meter and downbeat as on a steady source; few straight pieces (linear
in beats, corners on downbeats, at least two bars, a jump = two corners)
through the beats. The curve counts only if its beats lie close to it, the
tempo changes by 3 % or more, it does not go up and down within a few bars,
and its beats hit onsets that the best straight grid misses — else the result
is exactly the one of `detectTempo` (a steady source with even beats does not
even run the search). Checked on 2026-12-26 with synthetic grooves, piano,
syncopation and house (ramps, jumps, ritardando, up to 20 ms jitter) and with
230 windows of five steady songs (20 to 60 s) and the whole songs without a
false curve. Limits: 30 ms jitter hides a ramp; a change shorter than two bars
is not found; a note that rings out at the end can bend the last bars; what
`detectTempo` hears at the wrong level (syncopated kick without the beat, the
3:4 case) stays wrong in the curve. Reply: `tempoCurve`
`[{start, end, startBar, bars, bpm, bpmEnd, ramp}]` and `sectionCommands` for
`batch`; `bpm` is then the mean. The engine plays a ramp in steps, so the start
tempo of a ramp in the commands is set such that the section lasts as long as
in the recording (`describeTempoCurve`, `ops/Analysis.cpp`). `warpClip
{detect}` uses the same beats. `analyzeStructure`, `detectKey` and
`analyzeHarmony` follow the curve too when they detect the grid themselves
(no `bpm` + `firstDownbeat`; for `detectKey` also not on the own mix, which
has the project grid): bar lines come from the curve (`TempoResult::timeOfBar`,
`barAt`; a downbeat found near one wins), the reply carries `tempoCurve` and a
hint, `bpm` is the mean. The `sectionCommands` of `analyzeStructure` split a
part at a corner of the tempo (`verse 1`, `verse 1b`), a part inside a ramp
gets its stretch of it, a ramp at the end a bar `end` as its target
(`addPartPieces`, `addTempoCommands`). The other analysis ops with a bar grid
(`analysisGrid`) still take one steady tempo. Flow UI: Tempo in the Reference
and the Analysis panel shows the parts (`.tempocurve`) and "Build sections"
(`.tempobuild`), and offers no steady grid; Structure (`.structbuild`) and
Harmony name the tempos, and Structure sets no reference grid then. Tests
`tempo_curve_flow`, `structure_tempo_curve_flow`, test project and guide
`tempo-curve`.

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
semitones. Between two points the value glides in a straight line over beats,
as the piano roll draws it (since 2026-12-26; before, it jumped at each point):
from its rest value at the note start if the first point comes later, held
after the last one; two points at the same beat are a jump. The engine patch
`tracktion-note-expression-glide.patch` makes the messages
(`MidiExpression::visitPlaybackMessages`, one at most every 5 ms and only when
the 14- or 7-bit value changes). 4OSC reads it with its `mpe` property (setting `MPE` in
`PluginSettings`); `mpeWarning` (ops/Media.cpp) warns when the instrument of
the track is a 4OSC or modular synth without it and names the switch in its
card, since the Flow UI shows the text (test `mpe_hint_flow`). Piano roll: orange bend line per note,
Shift+drag on a note = bend ramp via `editNotes`; saving the roll sends the
expression along with `setMidiNotes`. Test: `mpe_flow`, test project and
guide `mpe-bend`.

**Recording expression per note** (2026-12-26, `RecordedExpression.{h,cpp}`;
decision `docs/decisions/2026-12-26-record-note-expression.md`): a watcher per
open MIDI input runs all the time, because a keyboard sends its MPE zone and
bend range when it is switched on. `record` start lets it keep the messages
(`beginRecordedExpression`), the stop turns them into song time and note
expression (`endRecordedExpression`, before the transport stops), and
`applyRecordedExpression` puts that on the notes of the take by pitch and start
(within 30 ms), before the take is rendered.
- **MPE**: recognised from the channels of the notes; then the engine records
  per note (`recordToNoteAutomation`, set at every stop). Its values assume a
  bend range of 48, so they are written anew with the range of the keyboard.
  Bend, pressure and CC 74 of the master channel stay controllers of the clip.
- **MIDI 2.0**: an own UMP connection to the device (the engine's one converts
  to MIDI 1.0 and drops the per-note messages). `PerNoteReader` turns per-note
  bend (range from registered controller 0/7, else 48), key pressure, registered
  per-note controller 74 and per-note management into an MPE stream. Not read:
  the pitch in the note-on attribute, assignable per-note controllers.
- Both go through `readMpeNotes`, the same reader as for .mid files, so a take
  also keeps few points per note, not one per message (`fitPoints`).
- `record {on: false}`: `takes[].expressionNotes`, `warning` when the 4OSC of
  the track does not read MPE.
- **Live** (2026-12-27): a track that hears a MIDI 2.0 keyboard and whose
  instrument reads MPE gets the notes of channel 1 as the MPE stream of
  `PerNoteReader`, not from the engine (`updateLiveExpression`, after every op;
  engine patch `tracktion-live-note-targets.patch`). Wheel, pedal and
  controllers still come through the engine, on channel 1 = the master channel.
  From the 16th note at once a note sounds without expression. The recording is
  not touched by this.
- **Which instrument reads MPE** (2026-12-28, `readsMpe` in `PluginSettings`;
  with layers all of them must): the 4OSC and the modular synths by their own
  `MPE`, External MIDI at a MIDI 2.0 port always (it sends per-note messages on
  one channel). A VST3 or LV2 instrument and a device at a MIDI 1.0 port do not
  tell, so the user does: setting `Reads MPE` (off by default, `dawdReadsMpe` in
  the state of the module, only written when on; a recipe carries it as a
  `setParameter` step). It changes nothing in the plugin: MPE must be on there
  too. Without it the keyboard plays without its per-note messages, as the bend
  of one note could move all of them.
- A test instance also opens the inputs whose names start with
  `UNIDAW_TEST_MIDI_IN`. Test: `record_expression_flow`
  (`tests/midi2_keyboard.py` = an MPE and a MIDI 2.0 keyboard); live:
  `live_expression_flow`, `live_expression_instruments_flow`.

**Piano roll zoom and grid** (2026-12-18): only the Flow UI, no op. The
columns of the roll stay sixteenths at the tempo of the section; `prColW`
(3–48 px per sixteenth) and `prRowH` (8–24 px per row, CSS variable
`--pr-row`) zoom it, `prGridName` is the snap step (1/4, 1/8, 1/8T, 1/16,
1/16T, 1/32 or off). All three stay in `localStorage` (`dawd.prView`).
Drawing starts a note in the grid cell under the pointer, moving goes by
whole grid steps (a note between the lines keeps its offset), the clip
end snaps to the nearest line; Ctrl = free. Header: Grid choice, − + for
time, ↕− ↕+ for rows; Ctrl+wheel and Ctrl+Shift+wheel zoom around the
pointer. Notes stay seconds from the clip start as before; those of a new
clip are rescaled when its start moves to another tempo (`prKeepBeats`,
2026-12-30, test `draft_tempo_flow`). Test:
`piano_roll_zoom_flow` (`tests/piano_roll_zoom_check.js`), test project
and guide `piano-roll-zoom`.

**Snapping in the timeline** (2026-12-26): only the Flow UI, no op.
`clipSnap` gives the nearest line of the clip grid (by zoom, bar down to
1/16, counted from the section start) or the nearest section border
(`sectionBorder`), whichever is closer — a section may end between two grid
lines. Clip drags, automation points, files dropped on the timeline, markers
(double-click in the ruler, drag), both ends of the ruler selection (Analyze,
+ Mark, + Sub; 2026-12-30) and the ruler playhead use it; a moved
clip also puts its end on a border when that is closer than the grid line
for its start (at most `CLIP_SNAP_PX`). Shift = free (ruler: Ctrl, because
Shift+drag selects there). The edges of a section use `sectionEdgeSnap`: the
same grid, but always counted in the section that ends at the edge, also
behind its old end, where the next section may have another tempo, and with
a ramp in the steps of the engine (`sectionSeconds`). `rulerLabel` shows
place and grid in the ruler while an edge, a marker or the selection is
dragged; a drag that ends on the old place sends no op. An
automation point moved only up or down keeps its time. Test:
`section_snap_flow` (`tests/section_snap_check.js`), test project and guide
`section-snap`.

**Clip onto another track** (2026-12-30): `moveClip` and `duplicateClip` take
`toTrack` (name or index; only a track of the same type). `clipTargetFor`
(`ops/Media.cpp`) follows the rules of `addMidiClip`: into the named or the
playing lane, a new lane only for the first clip of the track, overlap = error
(decision `docs/decisions/2026-10-29-ueberlappung-fehler.md`), a silent lane
plays from then on (`mutedLanes`, `warning`). Without `start` the clip or copy
keeps the time of the clip; its own track as `toTrack` changes nothing. The
clip keeps notes, level, fades, live chain, ARA edits and links, and its name
if that is free there; the mark of a pattern (`setMidiNotes copies`) goes,
because a pattern belongs to one track; a favorite follows. The freeze guard
checks both tracks. One node action (`toTrack` = index of the lane) and one
undo step, on the node of the source track. Flow UI: drag up or down
(`makeClipDraggable`). Test: `clip_to_track_flow`
(`tests/clip_to_track_check.js`), test project and guide `clip-to-track`.

**MIDI controllers and export** (2026-10-24): controller events (CC,
pitch bend) lie in the `MidiList` of the clip in beats from the start of the
content, values in 14 bit (CC `<< 7`, pitch bend 0..16383). The API speaks
beats from the clip start and MIDI values (CC 0..127, `pitchBend`
−8192..8191): `setControllers` replaces the curve of a controller,
`clipNotes` reads it (`clipControllers` in `EngineHelpers`), `copies: true`
changes all clips of the pattern as with `setMidiNotes`. `setMidiNotes`
replaces only the notes, the curves stay. Splitting and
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

**MPE in the .mid file** (2026-12-26): if a clip with expression per note is
in the range, its file track is an MPE one (`addMpeSetup`/`addMpeNotes`,
ops/Media.cpp): at tick 0 the MPE configuration message (lower zone, 15
members) and the bend range 48 per member channel, then every note of such a
clip on a channel of 2–16 with bend, pressure and slide (CC 74) before its
note-on and the glides between its points until its end, from the same
function as the playback (`visitPlaybackMessages`). A note
takes the channel that has been free the longest; more than 15 at once share
channels. Clips of the same track without expression and all controllers stay on
channel 1, the master channel. `addClip` of a .mid with such a
configuration message reads the expression back into the notes
(`readMpeTrack`, EngineHelpers; bends to 0.01 semitones). `fitPoints` turns
the hundreds of messages of a glide back into the few points whose lines follow
them within 0.03 semitones (pressure and slide 0.008); a larger step after
more than 50 ms of rest becomes a jump. A file with
expression on several channels but without the message is read as before, all on one channel.
Test: `mpe_midi_file_flow`.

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

Names and units of the targets: `label` carries the names from `nodeNames`
(`Routing.h`) — track, group, own name of a module or clip plugin, else that
of the plugin, with the id behind it when several unnamed ones share it
("Compressor (p4)"). `pluginDisplayName` gives Low Pass and Equaliser the
name they are picked by (the engine says "LPF/HPF" and "4-Band Equaliser";
`addPlugin` still takes those). The `value` of a plugin parameter stays 0..1;
next to it stand `text`, `real`, `realUnit`, `realMin`, `realMax` as in
`listParameters`. In lists (`listAutomatable`, `state.automation`) an external
plugin gives only `realUnit`, because each text is a call into its host process;
`automation {param}` gives all of them. `automation {param, texts: true}` adds
`[[value, text], …]` over the range, with which the lane shows points and value
in Hz, dB, ms or words. The Flow UI keeps the list and loads it again when the
tracks, modules, names or connections in `state` change (`autoTargetsKeyOf`),
not for levels: with large plugins the op is slow. Test:
`automation_names_units_flow`.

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
second (Hz); the steps are in `stepData` of the modifier. A step glides to
the next value over 15 ms (at most half a step) from the edge in song time,
so a gain or filter parameter does not click; choices and whole numbers jump
(they would run through everything in between), the fader keeps the smoothing
of the engine (patch `tracktion-step-modifier-glide`; test
`step_modifier_glide_flow`). The same goes for the jumps of an LFO (saw,
square, steps, random) and of an automation curve with `curve: step`; while a
value moves this way, and all the time with a sine, triangle, saw or noise
LFO, a built-in effect computes in parts of 16 samples. `random` and `noise`
depend only on the song time and the id of the modifier, so every render is
the same (test `lfo_glide_flow`). Low Pass takes any jump of its Frequency
without a thump: the state of its filter is the signal, not a product with the
coefficients (patch `tracktion-low-pass-frequency-jump`; test
`low_pass_jump_flow`), and so do the four bands of the Equaliser (patch
`tracktion-equaliser-frequency-jump`; test `equaliser_jump_flow`). The Phaser adds its feedback to the direct signal, up
to 12.7 dB on a tone at the default Feedback, and takes other tones away, so no
fixed gain fits every signal. Its setting Level Match keeps it as loud as its
input: a gain follows the power of input and effect (100 ms), the held peak of
the input is the limit. A wave with many harmonics (a bare saw) still comes out
about 3 dB quieter, because the all-passes make its peaks higher. It is on in a
new Phaser and off in songs and presets without the value; Output (dB) is a
plain gain behind it, 0 by default (patch `tracktion-phaser-output-level`; test
`phaser_level_flow`). If the fader moves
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
the arrow next to it (`#autoRecModeBtn`) opens the three modes and arms the
chosen one (decision
[2026-12-30-automation-recording-modes-in-a-menu](docs/decisions/2026-12-30-automation-recording-modes-in-a-menu.md);
test: `automation_modes_flow`). `recorded` in the results names every target
with `param` and `label` ("Chords · Volume"). At the song end no reply can
carry it: `position.automationRecorded {seq, recorded: [{param, label,
error?}]}` does until the next play, `seq` is new per pass, and every window
of the Flow UI names the targets once in the status line. A pass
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
the rack instance; that lookup searches the whole edit, so the punch-in at
play start asks only for parameters with a curve, once per plugin (asking for
all of them held the message thread for seconds in a large song; test:
`play_start_wait_flow`). Write punches in at play start with the set value of a
parameter (`tracktion-write-punch-in-set-value.patch`): the engine read the
base value, which follows the old curve once playback runs — under load the
old curve stayed. Behind a curve the set value can be any old one, so
`startAutomationPass` first makes the value the control shows (curve value, or
what was set since; `automationHeld`) the set one: write holds it from play
start, heard and recorded, also over the node change of an auto-branch. While
write is armed and the song is stopped, a control that is set stays there
(`WriteStartScope`) instead of going back to its curve in the next audio block,
until play, write off or a new curve. A value
held for more than 200 ms and then moved is a step, not a ramp from the start of
the hold, and write never ends 2 s after a move like touch
(`tracktion-automation-record-hold.patch`). Test: `automation_write_flow`. A plugin initialised during playback (graph rebuilt, e.g.
by a MIDI device scan) resets the recording status of its parameters while
the engine keeps their entries; the next move added a second, empty entry
and the flush timer crashed unidaw (stop and song end then seemed dead).
`tracktion-automation-record-one-entry.patch` keeps one entry per
parameter. Test: `automation_record_rescan_flow`. At the end of a touch or
of a pass the old curve goes on with its own value at that place
(`tracktion-automation-touch-end-old-curve.patch`): the engine read it from
the curve it had just written over and drew a slow ramp to the next old point.

**Capturing automation afterwards** (`captureAutomation`, since 2026-12-24,
`source/AutomationCapture.*`, decision
[2026-12-24-capture-automation-as-latch-afterwards](docs/decisions/2026-12-24-capture-automation-as-latch-afterwards.md)):
while the song plays with `automationRecord` off, one listener on all plugin
parameters of the edit collects value changes with the playhead. A change
counts as a move only inside the handler of a control op (`isControlMove`:
`trackMix`/`groupMix` with volumeDb or pan, `setParameter`, `setWet`,
`setEdge`) or while the window of that plugin is open and no op runs —
loading a preset or syncing a fader is none. `captureSync` runs after every
op and at 20 Hz while playing: it opens and closes the pass with the
transport, attaches the listener again after ops that may replace plugins
and follows loop jumps (one segment per round; a round that covers an
earlier one drops it). The first move of a pass drops the moves of the pass
before. Moves are stored per plugin item id and parameter id, which are the
same in the copy an auto-branch loads (`captureAdopt`); any other change of
the edit clears them. So that an auto-branch does not end the pass, a
control op plays on from the playhead, as controllers did before.
`captureAutomation` writes the segments into the engine curves (value before
the first move, moves, last value until stop, then the old curve),
simplifies them like the engine after recording, and books each target as a
`setAutomation` action of the current node — one undo step for all.
`state.automationCapture` and `position.automationCapture` = number of moved
controls. Flow UI: `#autoCapBtn`. Test: `capture_automation_flow`.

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
- **Addresses** (fixed, no generic op pass-through): `/unidaw/play` (from
  where the clock stands, like Play in the Flow UI),
  `/unidaw/stop` (without argument or number; 0 = button released, ignored),
  `/unidaw/play/from <s>`, `/unidaw/loop <0|1>`, `/unidaw/section/<name>` and
  `/unidaw/marker/<name>` (play from there; names case-insensitive),
  `/unidaw/track/<name|index>/volume <dB>` | `fader <0..1>` | `pan <-1..1>` |
  `mute <0|1>` | `solo <0|1>` (`trackMix`),
  `/unidaw/plugin/<module>/<parameter> <0..1>` (`setParameter` normalized).
  OSC forbids spaces in addresses: `_` stands for a space (first the name as
  written, then with spaces). Bundles are run in order, time stamps ignored.
  `oscSettings` returns the list (`addresses`). `<module>` is the id or the
  module's own name; a plugin name is no address, its error names the ids
  (`pluginNameHint`, as with `connect`).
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

## Ableton Link

Op `abletonLink` (family session, `ops/Link.cpp`, `source/Link.{h,cpp}`):
tempo, bar phase and optionally start/stop with other Link apps on the
computer or the local network (decision
`docs/decisions/2026-12-23-ableton-link-playback-follows.md`). A setting of
this computer (`link.json` in `--config`: enabled, startStop, lead), off by
default; no node action, no undo.

- **SDK**: header only in `dawd/third_party/ableton-link`
  (`tools/fetch_ml.sh`); CMake sets `UNIDAW_WITH_LINK` for `Link.cpp`, the
  only file that includes it. Without it the op reports `available: false`.
- **One session per process** (`Session`). The engine's `AbletonLink`
  belongs to the edit, and unidaw loads a new edit on branch, checkout and
  undo; it stays switched off.
- **Audio thread**: the patch `tracktion-playback-block-hook.patch` calls
  `EngineBehaviour::playbackBlockStarted` once per block of live playback
  (never in renders) → `linkPlaybackBlock`. Callback time through Link's
  `HostTimeFilter`, plus device and plugin latency, gives the time the block
  is heard; the bar position of the song is compared with the phase of the
  session. Quantum = bar of the section, in quarters.
  - Alone: the song writes its tempo and bar into the session, so an app
    that joins finds them and nothing jumps here.
  - With others: `setTempoAdjustment` (session tempo / song tempo, half or
    double time beyond √2). More than 30 ms off: jump (`postPosition`) — on
    start back by up to one bar, also below 0 (silence), while playing the
    nearer way, inside a loop. 3 to 30 ms: at most 2 % faster or slower until
    below 0.5 ms.
  - While recording: speed of the song, no jump.
  - The speed goes to the engine in every block, also 1 and with Link off:
    the playback context keeps the last one, also across a stop and a new
    session.
- **Message thread**: `linkApply` after every op and in the 2 s housekeeping
  timer sends the song tempo while stopped (alone or `lead`);
  `linkTransportChanged` after `play`/`record` sends start and stop. A start
  or stop from the session runs as `play {on, link: true}` through
  `executeOp`; the end of the song stops only unidaw.
- `position` carries `speed` (1 = tempo of the song) so the playhead and
  the video of the Flow UI run along.
- **Test app** (`test {bpm, play?}`): a second Link peer inside unidaw, for
  trying it without another program; refused among real apps.
- **Tests**: `UNIDAW_LINK_PORT=<port>` keeps Link on the loopback interface
  and on its own discovery port (`linknet` in `Link.cpp`); the suite sets it
  for every instance, so no test joins a real session. Test:
  `ableton_link_flow`.
- Flow UI: settings, section Ableton Link (`renderLinkRows`, `#setLink`).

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
  recording (record moves it to the take lane and back) and not while
  record has armed the lane and is about to start. A record from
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
  (section Automation recording); with it off `captureAutomation` turns the
  moves of the last playback into curves afterwards.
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
(extenders, master fader, op `mainMix`),
[2026-12-26-mackie-vpot-modes](docs/decisions/2026-12-26-mackie-vpot-modes.md)
(V-Pots on sends and plugin parameters).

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
  `mackie_flow`.
- **V-Pot modes** (`UnidawMcu::VpotMode`): buttons Send 0x29, Pan 0x2a (and
  Track 0x28), Plug-in 0x2b, Select 0x18..0x1f, cursor 0x60..0x63 (up, down,
  left, right). The engine stays in its pan mode; `render` writes display,
  rings (0 = nothing on the V-Pot) and `sendModeLeds` the buttons, every
  other tick and after `faderBankChanged`. Send: `sendTargets` = the audio
  modules some track sends to, `sendsOf` = sends from the track or its
  chain; V-Pot = `setEdge` 0.02 per step. Plug-in: modules of
  `ownChainOf` of the selected track (default the first), V-Pot =
  `setParameter` 0.01 per step (discrete: one state), page = 8 per device.
  A press changes the state at once and queues `mackie {mode | track}`, so
  the event log and guided steps see it. Reply: `mode`, `selected`, `vpots
  [{channel, name, value}]`, `target` (send: plugin, name, index, count;
  plugin: also page, pages). UI: `select[name=mackieMode]`, `mackieTrack`
  (only in Plug-in), `#mackieVpots`, `#mackieValues`; the rows of Mackie, OSC,
  Link, Push 2 and Sync in ask again every second while the dialog is open (`followRows`, test
  `settings_follow_flow`). Outside Pan the level meters of the
  device are off (they share the value line). `displayText` makes every
  text ASCII. Test project and guide `mackie-modes`, test
  `mackie_modes_flow`.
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
  the master fader (pitch bend channel 9, touch note 0x70), the buttons
  Pan, Send, Plug-in and the cursor, the assignment display. Choose the
  port under "Mackie in". `--extenders n` (0..3) adds n extenders with a
  port each ("unidaw Mackie Sim XT k", device-ready sysex with 0x15,
  display sysex 0x15), 8 strips and a display each on the same page —
  choose them under "XT k in". `--port 14:0` connects to the loopback
  instead and drops its own echoes (sent message, same bytes, within 1.5 s,
  once). Its ALSA client keeps 2000 incoming events instead of the default
  200: unidaw starts the MCU with about 400 cells (LEDs, start text, then
  the track names), and a reader late under load lost the last ones — the
  display kept the start text. What is lost anyway counts in `overruns`
  of `GET /state`. A sysex from unidaw (a UMP client) arrives in pieces of
  6 bytes, one event each; the simulator joins them up to F7. Another
  status byte in the middle ends the sysex (MIDI 1.0) — on one port that
  only happens with a second sender — and counts in `brokenSysex` (the echo
  of the simulator's own message on the loopback leaves it open), as
  does a piece without its start. `displayWrites` of a device keeps its
  last 8 display sysex (`offset`, `text`): a name missing on the display
  shows whether unidaw sent it. A port belongs to one device in unidaw, so on the loopback only
  one device of the simulator is on it (at the start the MCU), `POST
  /attach {xt}` switches (0 = MCU). JSON API of the page: `GET /state`
  (MCU at the top level, `extenders [...]`, `attached`, `overruns`, `brokenSysex`), `POST /press`,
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
  0.5. Weights 0.3/0.25/0.375/0.1/0.1/0.1 (the distance is the weighted
  mean of the known parts), `clap` and `spectrum` from listening judgements
  (below); thresholds chosen.
  `worst` names the three parts with the largest contribution with the values
  of both sides.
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
  the result names `compare`. Sound only: `clap` hears the hits of both sides
  one after the other (`hitVector`: from each onset the shorter of the two
  median note lengths, 0.1–1 s), without pauses and tails — over the whole
  render a long release filled the pauses of a sparser rhythm and counted as
  closer. `envelope` from attack/release
  (ratio, factor 4 = 1) and sustain (/ 8 dB) per note; the release here is the
  time for 20 dB at the fastest fall between two onsets (`fallMs`, 50 ms …
  3 s; from the envelope alone, detected note ends are too late for it), `motion` from the
  darkening within the tone (`noteSweepOct`); the reference on its detected
  notes (`refOwn`), the candidate on those it plays. If the reference holds
  its notes legato, its attack is missing. A mixed reference and a nearest hit that
  sounds like a bass unlike the own sound (CLAP class) each give a hint.
- **Mixed reference** (`mixedReference`, `layers` ≥ 2, pulse or chord layer):
  the other instruments add to its bands, so `spectrum` counts only the bands
  in which the candidate has too much; its level against the mix is the median
  gap over its own strong bands (down to 10 dB below its strongest).
- **Checked with known sounds** (2026-12-25: 20 random 4OSC sounds, 18 of them
  once the reference; places before the true sound among the 20, mean). Clean
  reference with detected notes 0.4 (first in 14 of 18), another rhythm 0
  (first in 9 of 9 checked). Pad and drums mixed in and recognised (5 references, 10 cases):
  9.0 → 2.6 with the one-sided spectrum; without the hint nothing changes
  (pad under a line or chords is not recognised).
- **Weights from listening judgements** (2026-12-26): 20 pairs of 4OSC sounds
  against a reference, chosen so that the parts disagree, one listener; 13
  decided, 7 "cannot say", four repeats without contradiction. The first
  weights (0.2/0.25/0.25/0.1/0.1/0.1) agreed with 5 of 13, `spectrum` alone
  with 11, `clap` alone with 10. One factor on `clap` and `spectrum`, fitted
  with one reference left out, agrees with 11 of 13; every factor from 1.3 on
  does. 1.5 is a small one on purpose: larger ones put more wrong sounds
  before the true one in a mixed reference. With 1.5 the true sound comes
  first as often as before or more often, also on 12 references from 20 new
  sounds (detected notes 10, another rhythm 9 → 10, mixed 7, mixed with
  another rhythm 5 of 12); in mixed references its mean place falls (2.2 →
  2.8 and 2.8 → 3.5). `tuneSound` ends at the same values in six cases.
  A larger divisor of `spectrum` (8 or 12 dB, less at the cap of 3) agrees
  no better. No pair differed in `glide`, so its weight is unjudged.
- **matchSound**: candidates = current sound of the module, plus the catalog
  entries most similar by CLAP (`findPresets {like}`), filled up in the order
  of `listPresets`; without a module the catalogs (rendered grouped by
  plugin). Every candidate loads into a fresh copy of the plugin (the module's
  state, for the catalogs a new one), so it is measured as its `load` command
  gives it, not with knobs left over from the candidate before. Program presets in the throw-away edit by name if the number does
  not fit. A hit with a larger distance than the current sound carries
  `fartherThanCurrent` (loading it moves away from the reference); the
  Flow UI greys it and offers "Load anyway".
- **sameRole** (matchSound, off by default): only candidates of one class of
  the catalogs (`findPresets {class}`; presets outside the catalogs by the
  words in category and name, `classOfPresetName`); "synth" is no role and
  stays out. A class by name, or `true` = class of the module's current
  sound: it plays the phrase of the catalogs, and four of the five nearest
  named presets (CLAP) must agree, or one is practically the same sound
  (`classByNeighbours`); otherwise an error names the classes nearby. The
  current sound always stays a candidate. `role` and `roleFrom`
  (given/heard) are in the answer.
  Checked 2026-12-25 with a part of Surge XT, Dexed or MDA JX10 and a second
  instrument in the reference (22 cases, 8 candidates; the own sound another
  preset of the same class): the preset really played is among the
  candidates in 12 instead of 2 cases. Top hit against the clean part: with
  an exact stem closer in 9 of 11 cases, never farther (mean distance 0.79 →
  0.49); separated from the full mix with HT-Demucs closer in 5, farther in 5
  of 11 (0.88 → 0.68) — there the order of the hits says less, so listen to
  several. `true` heard the right class in 17 cases, was not clear in 5,
  never wrong. More than half of the catalog entries are "synth" and cannot
  be found this way, so it stays off by default.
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
  `batch` it answers at once for these jobs. `jobStatus` carries `step` and
  `steps` (`Job::step/steps`): renders done of the candidates (matchSound) or
  of the budget (tuneSound, may stop earlier). The Flow UI shows the whole job
  as one busy bar "render i/n · …" (`soundJobs` in `showBusy`), not one bar per
  `jobStatus` request (2026-12-18), with Cancel: the job ends after the render
  it is in, nothing is set.

## Long analyses

`analyze`, `detectTempo`, `detectKey`, `analyzeStructure`, `analyzeHarmony`,
`describeDrums`, `extractGroove`, `findRepeats`, `findClicks`, `audioToMidi`
and `analyzePitch` answer directly up to 60 s of audio
(`backgroundSeconds`); over that they answer with a job, and the message
thread stays free (decision
`docs/decisions/2026-12-29-long-analyses-are-jobs.md`). `background: true` or
`false` in the command overrides it. `jobStatus` of the finished job carries
the fields of the direct answer.

- **One way for all** (`runAnalysis` in `ops/AnalysisSource.*`): the handler
  opens the source on the message thread (`openAnalysisSource`: checks,
  licence, grid of the project — errors come at once) and passes the
  calculation as a function of the `AnalysisSource`. It must not touch the
  context: it runs directly or on the pool `JobList::analyses` (one thread,
  next to the pool of the separations, so an analysis does not wait for one).
  Loading the audio belongs to it. `findClicks` and `analyzePitch` keep
  results per file; a known one answers directly. Their caches have a mutex.
- **The song itself** has to be rendered first, and the engine only renders on
  the message thread. `MixAnalysis` renders a throw-away copy of the edit
  (`copyEditForRender`: saves the node and loads its file) in steps of about
  40 ms (`MixRender`, `RenderRun` in `ops/Processing.cpp`), commands run in
  between, then it hands over to the pool. So the result describes the song as
  it was when the command came. Making the copy loads its plugins once more:
  that is one wait at the start, long with many external plugins.
- **Progress and cancel** (`source/Progress.h`): the loops of the calculations
  call `progress::at (share)`; without a job around them it does nothing.
  `cancel` makes the next `at` throw, the job ends as `cancelled`.
- **Flow UI**: `jobApi` instead of `api` for these ops waits for the job and
  returns the result like a direct answer. Meanwhile the status line shows
  percent, seconds and Cancel; polls and all controls go on. When another
  project opens, or the audio editor shows another clip, the job is cancelled.
  Stem separation (clip, drums, reference) and Classes, always jobs, go the
  same way.
- The goal points (`measureGoal`) are jobs in steps themselves and ask with
  `background: false`; `compareReference`, `compareVoice` and `compareDrums`
  still answer directly.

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
  --mcp-config <file> --replay-user-messages --tools "" --allowedTools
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
- **Stop and start again** (decision
  [2026-12-30-agent-chat-start-continues](docs/decisions/2026-12-30-agent-chat-start-continues.md)):
  `agentStop` is also the way to end a running answer, so the next
  `agentStart` with the same CLI continues the conversation — Claude Code
  with `--resume <session>`, OpenCode with `--session` as for every message —,
  also after a crash. `new: true` (button New chat, `#agentNewChatBtn`)
  begins a new one, and so does another CLI or a restart of unidaw. The `start`
  event says it (`resumed`), the chat shows it as a line ("it still knows
  this conversation" / "new conversation: the agent does not know the
  messages above"); `agent.canResume` in `agentStatus` while nothing runs. If
  the CLI does not have the conversation any more, the `exit` event says so
  and the next start is a new one. Test: `agent_resume_flow`
  (`tests/agent_resume_check.js`).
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
  before the text, the `user` event carries it apart; the decisions of the
  project go before both when the chat does not know them yet, section
  "Decisions in the project"; the reply names
  `since` (agentStatus from there returns the events of this message),
  `message` (its number) and `turn`): Claude Code — one stream-json user
  message per line on stdin; OpenCode — a new process with the message
  as argument.
- **Sending does not wait for the message thread**: a render or an analysis
  holds the message thread for up to a minute (measured: `agentSend` 27.5 s
  behind a render, 1 ms when idle). Over HTTP `agentSend` therefore runs on
  the thread of its connection (`agentSendDirect` in `ops/Agent.cpp`, called
  in `main.cpp`), not through `executeOp`; guide step and event log follow
  on the message thread (`afterAgentSend`). It takes the open project (for its
  decisions) and `version` as the last finished command left them
  (`noteForAgentSend`): while another project is still opening, the message
  goes with the decisions of the old one, the next message brings the new
  ones. With `project` or from inside unidaw (Speak up, batch) it is a normal
  op. `AgentCli::send/start/stop` exclude each other (`callLock`); `agentStop`
  first ends the CLI, so a send that hangs on a full pipe returns. OpenCode's
  process is started by the reader thread, because `PR_SET_PDEATHSIG` ends it
  with the thread that forked it.
- **One message once** (`agentSend {sendId?}`, chosen by the sender, also in
  the `user` event): the same `sendId` again passes nothing on and returns the
  first answer (last 50 kept), so a send whose reply got lost can be repeated.
  The same text with another `sendId` is a new message.
- **Message while the agent works** (decision
  [2026-12-24-agent-chat-messages-while-working](docs/decisions/2026-12-24-agent-chat-messages-while-working.md)):
  it is accepted and waits — reply and `user` event carry `waiting: true`
  and no `turn` yet. A `delivered` event (`message`, `turn`) says when the
  agent got it and in which step. Claude Code (measured with 2.1.358):
  unidaw writes the line to stdin at once, with a `uuid`; the CLI hands it
  to the agent at the next tool result and repeats it then on stdout
  (`--replay-user-messages`: `isReplay`, same `uuid`) — the message joins
  the running step. Without another tool result the turn ends first and the
  CLI starts the next one with the message by itself: a new step. OpenCode
  has no open input: unidaw keeps the messages and starts the next process
  with all of them (joined by an empty line) as soon as the running one has
  ended, also after an error. `done` lists in `messages` the numbers it
  answered — who waits for an answer (Song goal, search, comments on the
  UI) looks for its number there, not for a `turn` (`agentAnswered` in
  `flow.html`). `busy` stays true until nothing waits any more. `agentStop`
  or the end of the CLI drops what still waits. Speak up does not send
  while the agent works.
- **Stream**: a reader thread turns the stdout lines into chat events with
  a running `seq` (at most 500 kept): `start`, `user`, `text`, `tool`
  (`name` without `mcp__unidaw__`, `input`, `op` — only for
  `unidaw_command`, a lookup with `unidaw_ops {op}` runs none), `toolResult` (`ok`
  from the reply of unidaw, `error`, `text` cut at 2000 characters),
  `delivered` (above), `done` (end of a turn, `ok`, `error`, `messages`),
  `exit` (`code`, `error` = last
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
- **Changes per step**: a message to the idle agent opens a step of the chat
  (a message that reaches the working agent joins the running one; `turn`,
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
  answer does not), input (`#agentInput`, Enter sends; the field is empty and
  the message in the log at once, before unidaw answers — "Sending …"
  (`.sending`), on an error "Not sent — <reason>" (`.failed`) with Send again
  and Discard; `agentOutgoing` in `flow.html`, one message after the other,
  replaced by its `user` event with the same `sendId`. The search (error:
  the text goes back into its field) and the buttons that send (hints,
  Prepare take, Song goal; a double click counts once) go through
  `agentPass` too. The log jumps to its
  end after sending; it stays open while the agent works — such a message
  shows dashed with "Waiting — the agent has not read it yet"
  (`.amsg.user.waiting`), then "✓ The agent got it", or "Not read — the
  agent ended before" (`.lost`)). Scrolling in one place (`agentStick`): while the log
  is at its end, a MutationObserver and a ResizeObserver keep it there —
  every new line, an answer filled after it was added, the tab shown again,
  the dock resized; scrolled up by the user it stays and `#agentNewBtn`
  ("↓ New") floats at its bottom. `#agentPrevBtn` / `#agentNextBtn` ("↑
  Prev" / "↓ Next", Alt+↑/↓ in the tab) put the own message before / after
  the top of the view at the top; after the last one the end. Polls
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
  `agent_follow_up_flow`: messages while the agent works with both stub
  CLIs — joined at a tool result, next step without one, stop, error —, the
  chat and the search in headless Chromium
  (`tests/agent_follow_up_check.js`); test project and guide
  `agent-follow-up`.
  `agent_send_flow`: `agentSend` answers while a render runs, `sendId`,
  decisions, guide, event log, Stop on a CLI that does not read; in headless
  Chromium with `agentSend` held back: at once in the chat, Enter several
  times = one message, error with Send again, lost reply, search, double
  click (`tests/agent_send_check.js`).
  `producer_chat_flow`: running op without its result, question and plain
  answer, the producer part of the system prompt (dots, box, "Undo this
  step" and the question in headless Chromium via
  `tests/producer_chat_check.js`); test project and guide `producer-chat`.
  `agent_chat_scroll_flow`: the log follows long answers, keeps the place
  when scrolled up with "↓ New", ↑ Prev / ↓ Next and Alt+↑/↓, phone size
  (`tests/agent_chat_scroll_check.js`); test project and guide
  `agent-chat-scroll`.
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
- **Producer agent** (planned): song goal, several references with marks,
  marks in the own song, assessment against the goal, take ratings and
  hints by unidaw or the agent; built so far: several references in the
  project (section "Reference songs in the project"), marks in the own
  song (section "Song marks for the agent"), the song goal and its
  assessment with next steps (section "Song goal in the project"; the
  system prompt tells the agent to read it with `songGoal` after `state`
  and how to assess) and take ratings (section "Take ratings") — concept
  [producer-agent-concept.md](docs/producer-agent-concept.md), decision
  [2026-12-11-producer-agent-goal-references-hints](docs/decisions/2026-12-11-producer-agent-goal-references-hints.md).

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
  ("project already open: … (switchProject)"). `treeSeed` writes
  `tree.json` before it parks anything: in a folder without write access it
  fails ("cannot write in dir: …") and the active project stays as it is; if
  the song file cannot be written after that, the parked project comes back.
  Test: `seed_no_write_flow`.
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
  this song" opens the song. Entries that open on one click (recent songs,
  test projects) open once on a double click too. The path on top is a
  field: a typed path plus Enter goes there (absolute, from `~` or from the
  folder shown). Test:
  `song_folders_flow`; test project and guide `song-folders`.

## Conventions (API contract)

- Guard messages are part of the API: `no edit`, `no tree`,
  `no tree / no edit`, `no tree open`, `recording in progress`.
- Every reply carries `version`; mutating ops count up before the handler,
  even if a guard aborts. Read-only ops do not count.
- The handler deletes nothing silently: check failures before side effects.
- Limits of the engine (`source/EditLimits.{h,cpp}`: clips per track, tracks,
  plugins per track): the engine leaves out what does not fit and reports
  nothing. Whoever sees a refusal calls `noteLimit` (the warning of the engine
  about clips in `HeadlessUIBehaviour`, new tracks and sends in
  `Routing.cpp`); after the handler `executeOp` turns a noted refusal into an
  error with the limit and restores the state before the op, also without
  `ok: false` from the handler. An op that `isUndoableOp` leaves out (`record`) checks
  `roomForTracks` before it changes anything. Decision
  `docs/decisions/2026-12-28-engine-limits-are-errors.md`. Test:
  `engine_limits_flow` (`UNIDAW_EDIT_LIMITS_SIM="<clips>,<tracks>"` sets low
  limits).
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
- Overload: above 98 % audio load the engine mutes the next block
  (`cpuLimitBeforeMuting`) and says nothing. `LiveLoudness` counts those
  blocks — it gets them too, and the load value it sees after a block is the
  one the engine checks before the next. `position`, `levels` and `state`
  carry `overload`: `null`, or `{active (muted in the last second),
  mutedSeconds (since the last play or record), hint (Freeze, larger
  buffer)}`. A muted block does not move the song on, so the playhead runs
  slower. The Flow UI shows a bar from 0.1 s on, until × or the next play:
  a row of its own above the status line, so it covers no control and no
  target of a guide (`UNIDAW_GUIDES_OVERLOAD=1` walks `guides_all_flow` with
  the bar on the page).
  `UNIDAW_CPU_LIMIT_SIM=<0..1>` sets another limit for tests
  (`overload_flow`).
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
- Flow UI: dialog "Open project folder", row "Test projects (n)" in the start
  folder below the recent songs: a click unfolds the entries (tag "test
  project"), so the own folders come right after the row.
- Test: `test_project_flow` opens every definition and checks the
  automation recording project, the bent automation ramps project
  (`automation-bezier`) and the release acceptance project
  (`release-acceptance`: one small song for the whole release — two audio
  and three MIDI tracks, effects, a reverb bus with sends, two curves, and
  a guide through the features of the release, among them the audio
  editor on Pad and the Main fader in the Mixer) and the release 0.4
  acceptance project (`release-acceptance-v0-4`: the same song with a
  sung-like line on Voice, two Lead takes, a Wide bus track, built-in
  effects as modules, a reference with a mark and a song goal; its guide
  "Tour of release 0.4" goes through song goal, song marks, take ratings,
  pitch correction, routing into a track, mixer snapshots, Tone Drive, a
  plugin preview and a subsection)
  in detail.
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
    `bend`). `"folder": { "path": "Live take" }`: the path in that key ends
    in this folder (the rest of the path differs per copy of a test project);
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
  the op its click runs (`track-add-plugin`: `addPlugin` on the track,
  `sidechain-cell`: `connect` with `sidechain`). `guideStart` fills
  `target`, `open` and `done` (unless the step has its own) and
  `component` from it (`resolvePlaces`, `ops/Guides.cpp`): unknown place,
  missing track, plugin or from and an unknown track are refused.
  `guidePlaces` lists `name`, `title`, `component` and `track` / `plugin` /
  `from: true`
  (read-only). A new panel with something to show gets entries there; a
  place names one click — the matrix cell (`.rcell[data-from-name]
  [data-to-name]`), not the matrix. A control that is missing until
  something else exists gets an `open` entry for that: a chain row in Simple
  without a free bus has no "+ send" and carries the class `nobus`, the place
  `send` then lights "+ Add plugin…" and says that a bus comes first
  (`send_no_bus_flow`).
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
  every re-render (`applyNodeUi`, `renderLinear`) and position poll; `#guideShade` greys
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
  Both sizes run at once: the desktop on the suite instance, the phone on a
  second one (port + 1, own config and Ableton Link port). With less than
  4 GB of free RAM (`UNIDAW_GUIDES_PARALLEL_GB`) they run one after the other.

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
- `tests/run.sh` — builds and runs the custom feature tests through the
  command API: like the push, the direct tests of the change of the working tree
  against `origin/main` and at most 30 random ones of the others it affects
  (`tools/hooks/push_tests.py`, decision
  [2026-12-29-runs-by-hand-choose-like-the-push](docs/decisions/2026-12-29-runs-by-hand-choose-like-the-push.md)),
  or the ones in `UNIDAW_TESTS`; none known = only the build. The
  full suite (`UNIDAW_TESTS=full`) runs only at night (decision
  [2026-12-24-full-suite-only-at-night](docs/decisions/2026-12-24-full-suite-only-at-night.md))
  (own instance on port 7411 or the next free base port 7441,
  7471 …, temporary projects). MIDI recording runs headless through the ALSA
  loopback (client 14:0); the tests on it run one at a time across all
  parallel suites (`/tmp/unidaw-midi.lock`). The checks of the Flow UI
  run in headless Chromium through playwright (`tests/node_modules`,
  version in `tests/package.json`; `run.sh` puts it on `NODE_PATH`). A
  full run and `UNIDAW_TESTS=…,ui` need it: `tests/check_browser.sh`
  installs playwright and stops the run if Chromium does not start —
  otherwise every browser check would skip and the run would still be
  green (decision
  [2026-12-11-full-suite-needs-the-browser](docs/decisions/2026-12-11-full-suite-needs-the-browser.md)).
  `UNIDAW_TESTS=ui` = every test that drives the browser (derived from the
  code: the tests that look for playwright), among them the walk through
  all guides and places (`guides_all_flow`).
- `tools/affected_tests.py [--explain] [--direct] <files> | --base <ref> | --work <ref> | --check` —
  which tests a change affects: one line for `UNIDAW_TESTS` (suite order,
  with `health,treeSeed_fields` and, for a test in `CHAIN_TESTS`, the
  group A tests before it) or nothing. Ops of a source file and of the code
  that uses it (of an op more than 20 tests name only the tests about it,
  decision
  [2026-12-24-smaller-selection-for-wide-ops](docs/decisions/2026-12-24-smaller-selection-for-wide-ops.md)),
  tests that name a file, browser tests for the Flow UI;
  the rest in `tests/test_map.txt`, a central file
  (`full`) and a file without a line select no tests; a
  change that only registers a built-in effect (also its new profile and
  note) = its tests and those of the plugin list; a guide = the walk through
  this one, `guides_all_flow:<guide>` (decision
  [2026-12-27-new-plugin-selects-its-own-tests](docs/decisions/2026-12-27-new-plugin-selects-its-own-tests.md));
  `--direct` = only the few tests that belong directly to the change (a commit;
  the push of a branch adds at most 30 random ones of the rest, decisions
  [2026-12-27-small-commit-selection-before-pull-request](docs/decisions/2026-12-27-small-commit-selection-before-pull-request.md),
  [2026-12-29-push-runs-direct-and-random-tests](docs/decisions/2026-12-29-push-runs-direct-and-random-tests.md))
  (decision
  [2026-12-14-tests-mapped-to-source-files](docs/decisions/2026-12-14-tests-mapped-to-source-files.md)).
  Test: `test_map_flow`.
- Build: `cmake --build dawd/build -j$(nproc)`; start:
  `unidaw --port 7400 --log events.jsonl` (working folder `dawd/run`);
  `--help` lists all options, `--version` names the version — both only
  print; an unknown option or a missing value is an error (exit 2,
  test: `cli_options_flow`);
  `--interface-sim` replaces the real audio interface with the simulation
  and opens no real MIDI port, only the Midi Through loopback (the suite
  never holds the driver of the interface);
  `--window-sim` the plugin windows (no window on the screen);
  `--no-audio` opens no audio/MIDI device at all (only offline render and
  analysis). At start the engine still counts MIDI (`/dev/snd/seq`) and
  cards; so `tools/profile_plugin.py` starts unidaw additionally under
  `bwrap --tmpfs /dev/snd` and does not occupy the Fireface.
- `tools/measure_effect.py` — measures an audio effect with test signals
  (sine in level steps, tones at 100 Hz / 1 kHz / 5 kHz, exponential
  sine sweeps 35 Hz–9 kHz at −18 / −6 / 0 dBFS, IMD SMPTE and CCIF, a
  level step, short bursts, an impulse, white noise at two levels, a
  generated music clip): level curve, harmonics per level and frequency,
  aliasing rest, small- and large-signal frequency response,
  attack/release, transfer curve. Along each sweep gain and harmonics 2–10
  are read at 50 Hz–6 kHz (`SWEEP_POINTS`): a Blackman-Harris window around
  the moment the sweep passes the point, demodulated with k times the known
  phase of the input — the other harmonics turn into chirps and fall out.
  The points keep away from 44.1 kHz / n, where an aliased harmonic
  crosses a real one. `compare` checks them with the thresholds of the
  single tones; older measurements without sweeps compare on the rest.
  Bursts (3–100 ms at −18/−6/0 dBFS on a −30 dBFS tone of 1102.5 Hz, 40
  samples per period) show the time behaviour of level-dependent effects:
  the gain is read over one period (no harmonics) at fixed moments in the
  burst (against its end) and up to 400 ms after it (against the quiet
  tone before), threshold `burst_db`. These bursts all sit on the quiet
  tone, so the gain is already down when they come; `--silence-bursts`
  adds bursts out of silence and after gaps of 30–300 ms (`LONE`), each
  followed by a 3 s probe tone at −30 (also −12 and −42) dBFS: its gain is
  read up to 2 s after the burst against the end of the probe, threshold
  `lone_db`. A compressor that holds the gain down after a hit out of
  nothing shows there. The section gets the length of the
  signal before the clip goes in (a section that grows behind a clip
  inserts time and splits it), and the calibration render must match the
  signal second by second within 0.5 dB (`check_calibration`), else the
  measurement stops. A plan (JSON) lists the settings (base, one parameter in
  steps, grids for interactions); every value is measured against a
  render without the plugin. Every setting starts on a fresh instance
  (`removePlugin` + `addPlugin`, measurement version 4) and gets only its
  own values (base + group, in name order); the other parameters keep the
  default of the fresh instance and are not sent. A plugin that couples
  parameters inside (auto gain moves its output when the drive changes)
  otherwise sounds different for the same values depending on the setting
  measured before; a default sent after a coupled parameter can undo what
  the plugin set inside. `compare` checks two measurements setting by
  setting against proposed thresholds (exit 1 on a fail) — so a changed
  effect is measured with the same tool as the version before it.
  Starts its own unidaw like `profile_plugin.py` or uses `--port`. Before
  `addPlugin` it waits until `listPlugins` reports no `scanPending` (at most
  180 s): a file that loads slower than 10 s is scanned in the background
  and is unknown until then — Windows plugins through Wine and yabridge
  often take 20–60 s on a busy machine. `bwrap` is not the cause: the same
  "unknown plugin" came without it under load. A plugin still missing
  gets its `scanErrors`/`scanPending` entry in the error. Wine plugins:
  set `WINEPREFIX` for the call, the own instance inherits it. Test:
  `measure_effect_flow`.
- `tools/measure_instrument.py` — the sibling for instruments: notes in,
  audio out. Test notes (`SEGMENTS`): single notes C1–C7 (tuning, level,
  harmonics 1–16, rest between them), velocities, note lengths from 20 ms
  to 3 s (attack, level over time, release), the same note several times
  (spread of level, pitch and harmonics), one long note (drift, 1/6-octave
  bands), C3 to G3 overlapping and detached (glide time, level dip), chords
  of 1–12 notes (how many sound). Free-running oscillators, drift and random
  values per note make a null test useless (the report names how far two
  equal notes null), so every setting is rendered several times
  (`--repeats`, default 3) and every metric is kept as mean, standard
  deviation and count. Each render has a fresh instance and another number
  of unmeasured notes in front: an instrument may start its random numbers
  the same way every time, and then plain repeats are the same draw.
  `compare` allows the threshold plus 3 standard errors of the difference
  (scatter of B only up to twice that of A); the variation itself is a
  metric (`spread_*`, `drift_*`), compared as a ratio. A value on one side
  only (pitched against noise) fails. The plan has the form of
  `measure_effect.py` and measures one module at a time: `base` switches the
  rest off, a group turns the knobs of the module, `segments` limits the
  notes. With `reference` (the setting with the module open) a group also
  gets the response of the module: long note against long note in
  1/6 octaves, render by render, with cutoff, slope and resonance peak read
  as a low pass; a noise source fills every band. CPU time per voice: user + system time of
  unidaw and its plugin processes for held chords of 1, 2, 4 … voices, the
  smallest of three renders, slope over the voices in percent of one core at
  real time (a process that ends during a render, such as a plugin scan, does
  not count); `compare` shows it without a check, and only measurements under
  the same load compare. Every setting gets a fresh project and instance.
  Measurement data stay outside the repo. Test:
  `measure_instrument_flow`.
- `tools/fit_effect.py` — checks and fits a model of any effect against a
  measurement of `measure_effect.py`. The model is an offline renderer
  (`model in.f32 out.f32 key=value …`: the calibration render as raw mono
  float32 in, the output as raw float32 out); a project file next to the
  measurement names it, maps each parameter of the measurement from its
  displayed text to a model argument (`map`: choices via `values`, numbers
  with `scale`/`offset`; or a `mapper` file for couplings), lists the
  fitted `params` with start and bounds and may replace thresholds. `check` renders every setting through the
  model in parallel, analyses it like a measurement and counts the checks
  of `compare` outside the thresholds — one line per reference (a second
  measurement, e.g. with bursts, counts only its `keys`), with `--full`
  per group and threshold key, `--worst N` the largest failures. `fit`
  searches the params in one joint fit over all settings (Nelder-Mead on
  the params scaled to their bounds, cost: sum of
  min((diff / limit)², cap) over all checks; `--settings`/`--only` for a
  part, `--step` for a fine search near a fit, `--out` keeps the best after every improvement). Measurement data and
  the project file stay outside the repo. Test: `fit_effect_flow`.
- `tools/compute_run.py` — one budget of memory and processes for all
  compute runs on the machine
  ([decision](docs/decisions/2026-12-04-last-paralleler-laeufe.md), addendum
  2026-12-27). A run holds a locked file in `~/.cache/unidaw-compute/runs`
  with its share; the lock ends with its last process, so no share stays
  behind. It starts when the shares together stay within the budget and
  2 GB of RAM stay free after counting what the active runs may still take;
  the waiting runs go on in their order. Then the process moves into a
  systemd scope of its own (`MemoryMax`, no swap, `TasksMax`, CPU quota,
  `OOMPolicy=kill`); without a systemd user session only the waiting works,
  with a line that says so. `guard()` (called by `measure_effect.py`) lets
  the first process pool of a script take a share and caps its workers.
  `scratch()` makes temp folders on the disk with a lock: they go with their
  process, those of killed ones with the next call. Importing it ends the
  script when a file in the script folder is named like a module of Python
  (`glob.py`): Python would load that file instead, and a script that starts
  processes could start itself again. Test: `compute_run_flow`.
- `tools/compute_hook.py` — installs a hook that Python loads at every start
  (`usercustomize.py` in the user site folder, `sitecustomize.py` in each
  Python of uv, which its virtual environments load too). For a script below
  the folder given at the install (the run folders) it calls `guard()` of `tools/compute_run.py` in the
  checkout it was installed from; elsewhere it compares two paths and loads
  nothing. If it fails, the script runs without a limit. Test:
  `compute_hook_flow`.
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
- `docs/limits.md` — how much fits into a song before it stutters: tracks,
  clips, effects, own plugins, UI, API (measured with `bench/limits/`)
- `docs/limits-strategies.md` — ways to move these limits with measured
  benefit, effort, risk and an order
- `docs/decisions/` — all decisions since 2026-10-24 (list and older
  decisions in `README.md`)

(the `decision.*` entries up to 2026-10-23 were outside the repo, list in
`docs/decisions/README.md`; the `docs/` files are in the repo)
