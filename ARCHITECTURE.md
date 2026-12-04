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
   analysis). `executeOp` reports every op except the display polls,
   `loadNodeEdit` reports the phases, the engine reports every external
   plugin (`DawdEngineBehaviour`). SIGPIPE is off: a client that aborts
   during its command no longer ends unidaw. Before every route the server
   checks host, origin and, for POST, the token (section "Securing the
   localhost API").
2. **Dispatcher** — `source/OpRegistry.{h,cpp}`. One table with all ops:
   name, family, `mutating` (counts the version, is logged), guards (needs
   edit/tree, not during recording), handler. `executeOp` checks guards,
   counts the version, calls the handler, logs the event. `listOps`
   returns the table to agents.
3. **Ops per family** — `source/ops/`:
   - `Session.cpp` — project open/close, directories, daemon lifecycle,
     `batch` (several commands in one call: each one goes through
     `executeOp`, so guards, auto-branch, version and log apply per
     command; `stopOnError` is the default; not transactional;
     `quit`/`batch` are forbidden inside; the batch itself is not logged)
   - `Tree.cpp` — song tree (seed, branch, checkout, reset, status,
     `bounceNode`: the mix of a node as a child node, like a seed — one
     track "Bounce" with `bounces/node-<id>.wav`, the sections with tempo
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
     octave bands; mono references as dual mono; `compareReference` also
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
   - `Analysis.cpp` — music analysis for agents (family processing,
     read-only): `detectTempo` (tempo, beats, time signature, downbeat),
     `detectKey` (key, scale, chords per beat with bar/beat),
     `analyzeStructure` (sections with letter, role, bars, energy, chord
     progression and ready-made `addSection` commands for `batch`); the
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
     library is there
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
     `tracktion-rubberband-start-delay.patch` (`docs/engine-bewertung.md`)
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
     crest at the input) with hints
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
     `listAutomatable`, `automation`, `setAutomation`, `clearAutomation`
   - `View.cpp` — state, transport, mix (mute/solo, volumeDb, pan)
   - `Audio.cpp` — audio settings (`audioSettings`): buffer size global
     (`audio.json` in the `--config` folder), rate and recording bit depth
     per song (`tree.json`, applied at open). Under JACK through
     `pw-metadata` `clock.force-rate`/`force-quantum` and reopening the
     device (JUCE reads rate and block only when opening); unidaw releases
     only what it set itself, everything at exit. Under ALSA only its own
     device setup (0 = start value).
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
   playhead, sections + bands, tracks with waveform/notes from `clipPeaks`,
   file drop, arm switch per track — `armTrack`, record takes all armed
   tracks in parallel; double click on a MIDI clip = `setMidiNotes`,
   delete with undo toast = `undoDelete`), dock at the bottom (input, piano
   roll, routing matrix — Simple, Complex and Mixer with channel strips per
   track, all on the same graph). Design tokens as CSS variables in
   `:root`. `applyNodeUi()` is the one place that sets all visibilities
   from node, action choice, + state and song state.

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

User settings (`--config`, default `~/.config/unidaw`): `libraries.json`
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
  in, not a change of kind.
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
  scans in-process — everything as before the sandbox. An environment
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
- **Plugin scan in a child process** (sandbox on): `scanPlugins`
  (`ops/Processing.cpp`) gives new/changed files per format to
  `scanPluginFilesInChild`; the child (`unidaw --plugin-scan <fd> <format>
  <files>`) writes one JSON line per file to fd 3 (not stdout — plugins
  write there themselves). If it dies, the file in progress counts as broken
  (deadline 120 s per file), a new child continues with the next one. Broken
  files are in the scan cache with the reason (until they change) and in
  `listPlugins` `scanErrors`.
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

Plugins do not hang on tracks. Every plugin is a **module** in the project;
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
  (`docs/decisions/2026-10-24-spurnamen-als-adresse.md`).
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
- **No live chain on the clip**: the engine can have plugins per clip
  (`AudioClipBase::getPluginList`, in the graph before the fades), unidaw
  does not use it — plugins are modules (routing matrix), and parameters,
  presets, windows, automation, sandbox status, recipes and UI know only
  modules. A clip plugin would need all of that a second time; the reverb
  would also end at the clip end (the clip node runs only over the clip
  length).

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
`treeClose`, `treeOpen`, `treeSeed`, `treeReset`, `treeDelete`,
`treeCompact` and `newEdit` clear it (`clearsUndo`). `batch` creates one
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
`readAutomation` folds it back. `setAutomation` replaces all points (node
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

## OSC remote control

Live playing through OSC. `source/Osc.{h,cpp}`, op `oscSettings`
(`ops/Osc.cpp`). Decision: address scheme and network
(`docs/decisions/2026-10-26-osc-fernsteuerung.md`).

- **Receiving**: UDP, own thread (`OscListener`) with `DatagramSocket` and a
  small OSC 1.0 parser (`parseOsc`: messages, bundles, arguments i f s d h T
  F) — JUCE's `OSCReceiver` does not name the sender, its parser is not
  public; the message types come from `juce_osc` (part of the engine, no new
  dependency). Off by default; on only through `oscSettings {enabled: true}`
  (UI: audio popover). Binds only to `address`, default `127.0.0.1` — an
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
  DNS rebinding — also for `GET /ui` (the page carries the token) and
  `/audio`.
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
  `unidaw_command`.
- `tests/run.sh` — builds and runs the custom feature suite through the
  command API (own instance on port 7411 or the next free base port 7441,
  7471 …, temporary projects). MIDI recording runs headless through the ALSA
  loopback (client 14:0).
- Build: `cmake --build dawd/build -j$(nproc)`; start:
  `unidaw --port 7400 --log events.jsonl` (working folder `dawd/run`);
  `--interface-sim` replaces the real audio interface with the simulation;
  `--window-sim` the plugin windows (no window on the screen);
  `--no-audio` opens no audio/MIDI device at all (only offline render and
  analysis). At start the engine still counts MIDI (`/dev/snd/seq`) and
  cards; so `tools/profile_plugin.py` starts unidaw additionally under
  `bwrap --tmpfs /dev/snd` and does not occupy the Fireface.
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
