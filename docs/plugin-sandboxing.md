# Plugin sandboxing — concept

As of 2026-10-25.
Decision: `docs/decisions/2026-10-25-plugin-sandboxing.md` — accepted,
option C (sandbox now). Implementation in phases. **State of phase 4:**
section 0 below (phase 4, then 3, 2 and 1); structure in detail
`ARCHITECTURE.md`, plugin sandbox.

Question: how does unidaw survive the crash of a third-party plugin (VST3,
LV2)? Today the Tracktion Engine hosts all plugins in the unidaw process; a
crash in the plugin ends the daemon.

Occasion: on 2026-10-25 u-he Diva (VST3) took dawd-7400 down three times
(segfault in `Diva.so` when reopening the editor; Diva held on to the
IRunLoop of the first editor). Fixed by the JUCE patch
`dawd/patches/juce-vst3-process-runloop.patch` (0529b9f). systemd restarted
unidaw, the session came back, but the song did not keep playing.

Evidence: engine/JUCE from the submodule in main (`tracktion_engine` at
e42d82f, paths below relative to it), unidaw code in the branch,
measurements in `bench/sandbox/`. What has no evidence is marked as
**estimate** or **open**.

## 0 State of the implementation: phase 4 (2026-10-26)

Branch `sandbox-phase4`. LV2 runs in the host process like VST3; on by
default, `UNIDAW_PLUGIN_SANDBOX=0` turns it off.

What was added:

- **LV2 in the host:** audio, MIDI, parameters, state, programs (LV2
  presets), editor window (LV2 UI in the host), return path, crash
  recovery, block list, grouping (`plugin`, `single`, `dawd` = in process)
  — the same paths as VST3. The JUCE patches `juce-lv2-*` take effect in
  the host (same binary).
- **LV2 classes in the host:** the host loads all LV2 classes once per
  process (`searchPathsForPlugins`, like the scan child after the merge
  finding). Without that, the description of the instance says category
  "Plugin", `isInstrument` 0 (checked with an output in the host, MDA
  JX10: without it "Plugin"/0, with it "Instrument Plugin"/1); the engine
  takes it over (`ExternalPlugin::initialise`) and `isSynth` would be
  wrong. Cost: see `addPlugin` below.
- **Stale reports from the host (shared memory version 4, `outBase`):** on
  `prepare` and `setState`, LV2 reports all values from the ports. If that
  arrived before the host took over a pending unidaw value, and unidaw
  fetched it afterwards, the value jumped back (x42-eq: `setParameter Gain
  6` → back to 0 dB; `lv2_state_without_graph_flow` red). Every report now
  carries the unidaw value the host already had at that point; if unidaw is
  further along, the report is dropped.
- **Values that only a block brings** (patch parameters, values without a
  graph, patch `tracktion-flush-pending-values`): the 32-sample block of
  `passPendingValuesToPlugin` comes from the message thread. It now waits
  like a heavy call (up to 10 s instead of a real-time block, at least
  5 ms) and then immediately takes over what the plugin reported in it — in
  process, this goes to the listeners within the block itself.
- **Editor queue:** an open LV2 editor in the host queues changes for the
  next block. The engine only counts its own editors (`numOpenEditors`);
  for the window in the host, unidaw sets `markValuesPending`
  (`markLv2EditorPending`) before every op and every 100 ms — saving
  without a graph then gives that block, as in process. LV2 only (VST3
  reports editor values immediately over the return path).
- **Restart:** after `setState` and `prepare`, an LV2 in the new host gets
  32 samples before the audio thread takes it — restored patch parameters
  only come out of a block (before, unidaw showed gain 1.0 instead of 0.25
  after the restart; the sound was right).
- **Bypass (2026-11-05):** JUCE shows the LV2 port `lv2:enabled` as the
  parameter "Bypass" (inverted), but reported the port value to the
  listeners. The host passes reports on: after the first render, Bypass
  was On, and closing the window wrote it back — dry (x42-eq, LSP
  Compressor). Tracktion in process reads `getValue()` itself and was not
  affected. Patch `juce-lv2-bypass-notify` (`dawd/patches/apply.sh`);
  `plugin_sandbox_phase4_flow` checks it.

Evidence (port 8021, without an audio device: `bwrap --tmpfs /dev/snd`,
`PIPEWIRE_REMOTE` invalid — dawd-7400 was playing live):

- New `plugin_sandbox_phase4_flow`: two testgain LV2 in one host, render
  sample-identical (32-bit float) to in process, text as in process, patch
  parameters without a graph (gain 0.25 halves), undo; MDA JX10 in its own
  host, class instrument, first render after loading sample-identical (JX10
  sounds different in every further render, also in process: renders 2 and
  3 differ from render 1, render k is the same with and without sandbox);
  SIGKILL → both new in the same new host, gain 0.25 with text, render
  identical, undo; `single` = two hosts, `dawd` = in process, each render
  identical; x42-eq (`--window-sim`): a knob in the host comes back,
  closing books `pluginWindow`, undo/redo, edit file; hosts end with
  unidaw.
- `plugin_window_real_flow` with LSP Compressor Stereo LV2: real LV2 UI on
  Xvfb, with sandbox in the host (`_NET_WM_PID` = host), positions as in
  process.
- The LV2 tests `lv2_state_without_graph_flow`,
  `lv2_params_before_render_flow`, `find_presets_flow`,
  `sound_catalog_flow` now check where the plugin ran (`_check_hosted`):
  by default in the host, with `UNIDAW_PLUGIN_SANDBOX=0` in process.
- Partial suite (26 tests) with the default and with
  `UNIDAW_PLUGIN_SANDBOX=0`: 26/26 each.

Measurement with real plugins (`bench/sandbox/dawd_plugins_phase4.py`,
raw data `bench/sandbox/results-2026-10-26-phase4.jsonl`): Ryzen 7 4800H,
render only (blocks of 512, `ops/Processing.cpp`), song 30 s = 2583
blocks, median of 3; two runs at loadavg ~2, earlier runs under load from
parallel builds are also in the raw data. "mix": N × (Surge XT VST3 →
x42-eq LV2, Dexed VST3 → Dragonfly Room LV2, MDA JX10 LV2 → Dragonfly Room
VST3); "chain": one track, Surge XT → x42-eq → Dragonfly Room LV2 →
Dragonfly Room VST3 → x42-eq.

| Project | Mode | Hosts | Load | Render wall / CPU | PSS (unidaw) |
| --- | --- | --- | --- | --- | --- |
| chain, 5 plugins | in process | 0 | 0.17 s | 1.97 s / 2.7 s | 69 MB |
| chain | per plugin | 4 | 0.42 s | 2.15 s / 3.2 s | 103 MB (28) |
| chain | per module | 5 | 0.40 s | 2.16 s / 3.2 s | 110 MB (29) |
| mix, N = 2 (12 plugins) | in process | 0 | 0.31 s | 2.09 s / 6.4 s | 111 MB |
| mix, N = 2 | per plugin | 6 | 0.88 s | 1.96 s / 6.9 s | 177 MB (49) |
| mix, N = 2 | per module | 12 | 1.01 s | 1.79 s / 6.4 s | 221 MB (50) |
| mix, N = 4 (24 plugins) | in process | 0 | 0.60 s | 3.67 s / 13.4 s | 180 MB |
| mix, N = 4 | per plugin | 6 | 1.37 s | 3.01 s / 14.9 s | 276 MB (83) |
| mix, N = 4 | per module | 24 | 1.90 s | 2.66 s / 13.9 s | 403 MB (85) |

- **Overhead per plugin and block (latency within the block):** the graph
  computes the chain one after the other; with sandbox 0.18 s longer =
  70 µs per block for 5 round trips, so ~14 µs per plugin and block (512
  frames, render). No extra block latency (synchronous within the block,
  phase 1); the renders are sample-identical (tests above), so the latency
  of the plugins is compensated the same way.
- **CPU (render):** "per plugin": chain +19 %, mix +8 % (N = 2) and +11 %
  (N = 4); "per module": chain +18 %, mix +0.5 % and +3 %. Wall: mix with
  sandbox faster (−6 to −18 %; as in phase 1, cause not investigated).
- **Loading:** `addPlugin` of the first module of a plugin (starts the
  host): LV2 0.053–0.064 s instead of 0.017–0.022 s (MDA JX10, x42-eq,
  Dragonfly LV2: +0.036–0.047 s), VST3 0.043–0.225 s instead of
  0.017–0.157 s (+0.026–0.097 s) — loading the LV2 classes is not
  noticeable. `treeOpen` with sandbox +0.57 s (mix N = 2, 6 hosts) and
  +0.76 s (N = 4).
- **Memory:** "per plugin" +66 MB (N = 2) and +96 MB (N = 4) PSS compared
  to in process (6 hosts, ~21 MB per host at N = 2); "per module" +110 and
  +224 MB. unidaw itself gets smaller (libraries in the host).
- **Live: not measured** — dawd-7400 was playing over JACK on the device.
  Manual task: `python3 bench/sandbox/dawd_plugins_phase4.py --live
  10` with the device free (testgain LV2 with gain 0 on the master,
  silent).

Findings on the open points from phase 3 (no rework):

- **A hang in the render costs 30 s:** `roundTrip` waits in the render in
  50 ms slices for up to 30 s and only checks whether the host has ended
  (`pidfd`). A stopped or deadlocked host is only noticed after 30 s, then
  render error (decision: leave the deadline as it is).
  Possible without a shorter deadline: check in the slices whether the
  host is stopped (`/proc/<pid>/stat`, state `T`) or has used no CPU time
  for a few seconds — that catches SIGSTOP and deadlocks, not endless
  loops; but a plugin that legitimately waits on disk or on its own thread
  would also look "without CPU". How long legitimate render blocks of real
  plugins take at most: **not measured**.
- **Light calls share the host's message thread:** the callers of the
  control calls in unidaw run on the message thread (ops via `executeOp`,
  timer of the proxy, `flushPluginStateToValueTree` with
  `TRACKTION_ASSERT_MESSAGE_THREAD`), so one after the other; I found no
  caller on another thread (not fully checked). In the host they therefore
  mainly compete with the UI (open editors) and with a light request that
  already ran into its 2 s deadline. Measured (Xvfb with mini WM,
  `listParameters` of the second module, editor of the first open/closed):
  Dexed in one host 75 → 86 ms, in two hosts 56 → 72 ms; Surge XT 0.60 →
  0.61 s and 0.57 → 0.62 s (loadavg ~5.8) — no measurable cost from
  sharing. The round trip itself is more expensive: ~0.4 ms per parameter
  text (`listParameters` Surge XT, 776 parameters: 0.22 s in process,
  0.50 s in the host; Dexed 12 → 79 ms; x42-eq 2 → 15 ms; loadavg ~6). A
  fix would be an op for many texts at once — not built.

## 0a State of the implementation: phase 3 (2026-10-26)

Branch `sandbox-phase3`. **On by default** (own, last commit of the
branch, can be merged separately); `UNIDAW_PLUGIN_SANDBOX=0` turns it off.

What was added:

- **Grouping:** one host process holds several instances; unidaw sends one
  memfd per instance over a socket (SCM_RIGHTS). Default "per plugin" (all
  instances of the same plugin in one process, like Bitwig "By Plug-in"),
  configurable per plugin: `single` (one process per module) and `dawd`
  (in process). Op `pluginHosting {plugin, mode?}`, file
  `<config>/plugin-hosting.json`, applies the next time the plugin is
  loaded. unidaw does not offer "together" (all plugins in one process) or
  "per manufacturer" (the decision only names the default + the two
  exceptions).
- **Detect a crash and recover:** the proxy sees the dead host via `pidfd`
  (timer 50 ms and before every op), closes an open window of the module
  in unidaw (without an action) and loads the plugin in a new host: same
  description, bus layout, last read state, `prepare`. Only then does the
  audio thread read the new channel; values that unidaw set while the host
  was gone are sent afterwards. Windows do not reopen by themselves (Diva
  crashed on opening). What was changed in the editor since the last read
  state is lost (section 2).
- **Block list:** if a plugin crashes 2 times in 60 s (counted per plugin,
  one process death = one crash), unidaw no longer reloads it by itself:
  `state: blocked`, silent, a render returns the error as with a dead
  host. `reloadPlugin {plugin}` lifts the block and reloads. New instances
  (open project, undo, branch) load even when blocked — that is a step by
  the user, not a loop.
- **Hanging host:** light control calls (parameter texts, `info` from the
  timer, `hasEditor`, moving a window) give up after 2 s and return a
  substitute (text = number); the host may deliver later. Heavy ones
  (state, `prepare`, window open/close, program) wait up to 10 s, then the
  host is ended — their result must be correct. A watchdog (timer) ends
  the host when an answer has been open for 10 s or a real-time block has
  hung in the host for 5 s (before: silence until the next edit). Render:
  30 s per block as before, then ended. Ended = crash → restart or block
  list.
- **Status:** `routing.plugins[].sandbox` {pid, missedBlocks, failed,
  group, state running|restarting|blocked|failed, crashes, restarts,
  message}; `message` is the hint in English. `position.sandboxSeq` counts
  up on every change — the UI then reloads (sign in the chain slot, row
  with "Reload" in the parameter card, toast).
- **Plugin scan in a child process** (`unidaw --plugin-scan`, all formats,
  also LV2): if the child dies by a signal, a fresh child tries the file
  once more (a Windows plugin through yabridge sometimes aborts on a cold
  Wine start and loads the second time; or it waits past the deadline for
  a missing pipe — that gets the second try as well); after the second
  crash or deadline the file counts as broken, a new child continues; broken files in `listPlugins`
  `scanErrors`. A file
  slower than 10 s is scanned on in the background (deadline 120 s), the
  others come at once — after 2 s without an answer a new child scans the
  other files behind it in parallel, so several hanging files cost about
  10 s together;
  until its result it is in `listPlugins` `scanPending`. Since 2026-12-11
  also with `UNIDAW_PLUGIN_SANDBOX=0`: the switch only moves the plugins
  into the process, the scan (and the scan after the start) stays in the
  child (test `plugin_scan_no_sandbox_flow`).

Evidence (port 8021; scripts for the manual measurements in the
scratchpad, not in the repo):

- Suite `plugin_sandbox_phase3_flow`: two TestGain in one host; SIGKILL →
  both new in the same new host, gain 0.25 from the state, render
  sample-identical, undo; Dexed window closed after SIGKILL, open again in
  the new host; SIGSEGV within 60 s → `blocked`, render error,
  `pluginWindow` error, `reloadPlugin` → render sample-identical; SIGSTOP →
  `listParameters` 2.0 s (instead of up to 10 s), host ended after ~10 s
  and new; `single` = two hosts, `dawd` = in process, each render
  sample-identical; scan with a VST3 that triggers SIGSEGV on loading:
  `scanErrors` "crashed while scanning: signal 11 (Segmentation fault)",
  unidaw lives.
- Reloading a TestGain host (new process, load, state, prepare): 31–35 ms
  (5 runs, duration of the op `reloadPlugin`).
- Real time over the device (TestGain, gain 0.5): host stopped by SIGSTOP
  → ended and reloaded after 5.1 s, 437 missed blocks, level afterwards
  again −14.7 dBFS as before.
- Scan (fresh config, 601 plugins): in the child 6.7 s (with the crashing
  bundle and a second child), in process 4.8 s, same list; unidaw
  afterwards 44 MB instead of 188 MB RSS. The same bundle in the in-process
  scan: unidaw ends with SIGSEGV.

## 0b State of the implementation: phase 2 (2026-10-26)

Branch `sandbox-phase2`. Switch still `UNIDAW_PLUGIN_SANDBOX=1`, off by
default; without the switch nothing changes.

What was added:

- **Return path host → unidaw:** values that the plugin reports itself
  (editor, VST3 output parameters in the block), gestures and new
  names/programs come back over the shared memory and go to the engine in
  unidaw as in process (automation, undo, state). Fetched before every op,
  otherwise every 50 ms (timer). A value set by unidaw that the host has
  not taken over yet wins.
- **Parameter names of dynamic plugins:** after `parameterInfoChanged` the
  proxy fetches names, units, values and programs again.
- **Editor window:** the host process opens it as its own top-level window
  with the same position logic as unidaw (`NativeEditorWindow`); position
  from `windows.json`, closing via the title bar as op `pluginWindow`.
- **`changeProgramName`, bus layout** over the control channel.
- One bug from phase 1 fixed, one trap found while building:
  (1) the control and RT threads of the host could lose the first request
  (start counter only read in the thread) — `load` then hung for 60 s, the
  host was dead; seen at auto-branch with Dexed in 2 of 7 runs, after the
  fix 10 of 10 without a hang.
  (2) `hasEditor` creates a VST3 view in JUCE; LSP ends the process when
  there is no display (`[ERR] Can not open display`) — a first version
  asked it on loading and so lost every LSP host. Now the proxy only asks
  when a window is about to open (like unidaw in process: after checking
  for a display).

Evidence (port 8021, `tests/run_tests.py`; scripts for the window
measurement ran in the scratchpad, not in the repo):

- `plugin_sandbox_phase2_flow` (own instance with sandbox and
  `--window-sim`): a knob in the host's editor (Dexed, cutoff 0.25) is in
  `listParameters` immediately, books `pluginWindow` with auto-branch on
  closing, undo/redo, edit file, recipe in another project identical.
  Surge XT Effects: names and texts after render and after FX type
  "Reverb 1" the same as without sandbox. LSP Sidechain Compressor:
  sidechain bus in the edit file off/on again — render envelope and
  `sidechainInput` the same as without sandbox.
- Real window (desktop :0, GNOME/XWayland, Dexed, 2026-10-26): frame and
  content according to `xwininfo` in the same place as without sandbox —
  requested 60,80: frame 42,55, content 67,117; moved to 240,160: frame
  215,135, content 240,197; closed/opened three times without drifting.
  Closing via the title bar (WM_DELETE_WINDOW) → `window: false`, window
  gone, position in `windows.json`. Open across auto-branch and undo (new
  host process each time, same position). Diva and Surge XT: opened/closed
  three times each in the same host, twice via the title bar, no failure.
- **Dexed 1 LSB (from phase 1) does not come from the sandbox:** after
  `treeOpen` the first two renders also differ in process (1 LSB at
  16 bit, from sample 0 or from the second note), from the third render on
  all are sample-identical — in process and in the sandbox, also against
  each other (32-bit float; 2 sessions × 6 renders per mode each). The
  guess from phase 1 (message thread of the host) is thus disproved; the
  cause in Dexed is not investigated. The test now warms up two renders
  and compares exactly.

Not checkable via the API (manual check): turning a knob in the real
editor and closing, gestures (the engine uses them for recording
automation from knobs, which unidaw does not have), `changeProgramName`
(no caller in unidaw).

## 0c State of the implementation: phase 1 (2026-10-25)

Branch `sandbox-phase1`. Switch `UNIDAW_PLUGIN_SANDBOX=1`, off by default.

What works:

- VST3 plugins run one instance per host process (`unidaw
  --plugin-host`), hooked in via `PluginManager::createPluginInstance`
  without an engine patch. Audio, MIDI, parameters, playhead synchronous
  within the same block; latency of the plugin passed to the engine as
  before.
- Real time (audio graph over the device) and offline render.
- State (`getStateInformation`/`setStateInformation`), programs (list,
  change), parameter texts over the control channel — so edit file,
  `treeOpen`, undo, presets work as in process.
- Without the switch: engine factory unchanged, `routing.plugins[]`
  without the field `sandbox`.

Deviation from the concept (section 2): the control channel does not run
over the JUCE pipe (`ChildProcessCoordinator`) but in the same shared
memory with a futex. Reason: one mechanism instead of two, synchronous
calls from any unidaw thread without a detour over unidaw's message
thread. `pidfd` (poll) reports a dead host immediately — in the concept,
the broken pipe did that.

Evidence (suite `plugin_sandbox_flow`, measurement
`bench/sandbox/dawd_plugins.py`, raw data
`bench/sandbox/results-2026-10-25-dawd-plugins.jsonl`):

- TestGain VST3: render without/with sandbox sample-identical (32-bit
  float), also after `treeOpen` (state), parameter change and undo.
- Dexed (instrument, 2 notes, 2 s): 5 renders with sandbox, 2 differed by
  1 LSB at 16 bit (3.05e-5); in process 11 of 11 identical. Cause not
  investigated — guess: in the host, the plugin's message thread keeps
  running during the render, in unidaw it stands still (render on the
  message thread). The test allows 1 LSB. **Superseded by phase 2:** in
  process too, the first two renders after loading differ (section 0b).
- Real plugins, Ryzen 7 4800H, ALSA 512 frames/44.1 kHz, song 30 s, each
  N × Dragonfly Room Reverb (audio track) + N × Surge XT (MIDI track), a
  second agent was building in parallel; render median of 3, live 10 s:

| N | Mode | Load (`treeOpen`) | Render wall / CPU | live CPU (100 % = 1 core) | PSS |
| --- | --- | --- | --- | --- | --- |
| 1 | in process | 0.10 s | 1.18 s / 2.1 s | 26 % | 184 MB |
| 1 | sandbox, 2 hosts | 0.25 s | 1.21 s / 2.3 s | 29 % (unidaw 19 %) | 210 MB |
| 4 | in process | 0.37–0.38 s | 2.50–2.62 s / 7.2–7.3 s | 36–43 % | 254–256 MB |
| 4 | sandbox, 8 hosts | 0.99–1.00 s | 1.73–1.82 s / 7.2–7.6 s | 55–66 % (unidaw 22 %) | 357–359 MB |
| 8 | in process | 0.73 s | 2.99 s / 15.3 s | 82 % | 363 MB |
| 8 | sandbox, 16 hosts | 2.14 s | 2.73 s / 16.7 s | 98 % (unidaw 28 %) | 562 MB |

  (N = 4 measured twice, hence ranges.)
  - Loading: + 0.07–0.09 s per host process.
  - RAM: + 12–13 MB PSS per host process (estimate in the concept:
    25–35 MB).
  - Render: not slower — wall time the same (N = 1) or shorter (N = 4:
    −30 %, N = 8: −9 %), CPU time −1 to +9 %. The estimate "up to ~30–40 %
    slower" (section 3) does not hold with these plugins. Why it is faster
    with sandbox: not investigated.
  - Live: no missed deadline in any run; CPU +3 to +30 percentage points
    of one core, fluctuating a lot (N = 4: 55 and 66 %).
- Dead host (SIGKILL): unidaw lives, render reports an error after 0.56 s
  instead of a file, live silence; a new edit (e.g. `treeBranch`) starts
  new hosts.

Open after phase 4: `ARCHITECTURE.md`, plugin sandbox, "Missing after
phase 4".

## Summary

- The engine and JUCE offer **no out-of-process hosting** for audio
  operation. There is only the plugin **scan** in a child process
  (Tracktion) and the general IPC classes of JUCE (pipe, ping). unidaw
  does not even use the scan in a child process.
- But there is a clean **hook point without an engine patch**:
  `PluginManager::createPluginInstance` is a replaceable function. unidaw
  can return a proxy instance there that talks to a host process over
  shared memory.
- The measurement shows: a block can go to another process and back
  **within the same block** — without extra latency. Overhead per plugin
  and block: median 40–60 µs, maximum ~0.1 ms with real-time priority.
- The ways (a) process per instance, (b) per manufacturer/format, (c) one
  shared host share the same infrastructure (XL). The grouping is then
  only a setting (S) — Bitwig and REAPER offer several.
- Way (d) — crash recovery without sandbox — is M and fixes the pain of
  2026-10-25 (song stopped, windows gone, risk of a crash loop).
- **Recommendation:** build (d) now, plus the plugin scan in a child
  process. Build the sandbox infrastructure only when crashes still get in
  the way despite (d) or sales are coming up; then with grouping "per
  plugin" as the default.

## 1 What Tracktion Engine and JUCE offer today

| Building block | What it can do | Evidence |
| --- | --- | --- |
| Tracktion `PluginScanHelpers` | Plugin scan in a child process: the host starts its own binary with `--PluginScan:<pipe>`, sends one SCAN message (XML) per file, waits for FOUND; if the child process dies, a second attempt with a fresh process | `modules/tracktion_engine/plugins/tracktion_PluginScanHelpers.h:23` (`PluginScanMasterProcess : juce::ChildProcessCoordinator`), `:175` (`PluginScanChildProcess`), `:297–330` (flow, second chance) |
| … only for VST/LADSPA | LV2 is always scanned in process | `tracktion_PluginScanHelpers.h:344–354` (`shouldUseSeparateProcessToScan`: name contains "VST" or "LADSPA") |
| … only if the app enables it | `EngineBehaviour::canScanPluginsOutOfProcess()` is `false`; `main` must call `PluginManager::startChildProcessPluginScan` | `modules/tracktion_engine/utilities/tracktion_EngineBehaviour.h:70–85`, `plugins/tracktion_PluginManager.cpp:412–417, 483–495` |
| unidaw today | scans itself on the message thread (`format->findAllTypesForFile`), no child process; `DawdEngineBehaviour` does not override `canScanPluginsOutOfProcess` | `dawd/source/ops/Processing.cpp:1764–1830`, `dawd/source/Dawd.cpp:89–129` |
| JUCE `ChildProcessCoordinator`/`ChildProcessWorker` | start a child process, messages (MemoryBlock) over a named pipe, ping every second, connection counts as lost after a timeout (default **8 s**); a read error on the pipe reports the loss immediately | `modules/juce/modules/juce_events/interprocess/juce_ConnectedChildProcess.h:59, 152`, `.cpp:43` (`defaultTimeoutMs = 8000`), `.cpp:56–97` (ping thread), `juce_InterprocessConnection.cpp:389–395, 405–424` (`connectionLostInt`) |
| JUCE `XEmbedComponent` | embed a foreign X11 window in a JUCE window (Linux) | `modules/juce/modules/juce_gui_extra/embedding/juce_XEmbedComponent.h:142` |
| Tracktion `PluginManager::createPluginInstance` | replaceable factory for `AudioPluginInstance` ("can be set to provide custom behaviour"); VST3 and LV2 go through it on Linux (synchronously) | `plugins/tracktion_PluginManager.h:96–103`, `.cpp:38–42`; call `plugins/external/tracktion_ExternalPlugin.cpp:1941`; VST3/LV2 do not require asynchronous creation: `juce_audio_processors_headless/format_types/juce_VST3PluginFormatHeadless.cpp:111–114`, `juce_LV2PluginFormatHeadless.cpp:89–92`, switch `tracktion_ExternalPlugin.cpp:2237–2247` |
| Tracktion `CrashStackTracer` | remembers per thread which plugin the code is currently in (`CRASH_TRACER_PLUGIN`, e.g. around `processBlock`, `setStateInformation`) | `utilities/tracktion_CrashTracer.h:16–43`, `.cpp:101–125`; `tracktion_ExternalPlugin.cpp:724, 768, 1124, 1172` |
| Shared memory for audio | **not present** — no class in the engine or JUCE for audio between processes (`grep shm_open\|memfd` without hits except `MemoryMappedFile`) | grep over `modules/` |

Conclusion: unidaw would have to build out-of-process hosting itself. The
hook point for it (`createPluginInstance`) exists, without an engine patch.

## 2 Architecture of a sandbox (shared by a, b, c)

```
unidaw (engine, graph)                     plugin host process (unidaw --plugin-host)
 ExternalPlugin                           real AudioPluginInstance (VST3/LV2,
  └─ RemotePluginInstance  ──RT channel──>  same JUCE patches as unidaw)
     (AudioPluginInstance)  shared memory   editor window (own top-level
                            + futex          window, X11/XWayland)
                         ──control channel──> state, parameter texts, programs
                            JUCE pipe        window open/close/position
```

- **Proxy:** `RemotePluginInstance` (a `juce::AudioPluginInstance`) comes
  from `createPluginInstance`. For the engine everything stays a
  `te::ExternalPlugin` with the same `PluginDescription` (format "VST3"
  stays "VST3"). unidaw code that uses `getAudioPluginInstance()`
  (`PluginWindows.cpp`, `Presets.cpp`, `Sidechain.cpp`) sees the proxy.
- **Host process = unidaw binary in worker mode** (like the Tracktion
  scan: own binary, `tracktion_PluginScanHelpers.h:35`). So all JUCE
  patches from `dawd/patches/` also apply there, and the state blobs are
  byte-for-byte the same. This matters: edit files, undo snapshots,
  recipes (`.dawdpreset`) and the Dexed cartridge logic read the JUCE VST3
  blob (`Presets.cpp:251–262`) — they stay compatible.
- **RT channel per instance:** slot in shared memory (`memfd`/`shm_open`)
  with audio buffers (all buses, also the sidechain bus), MIDI events in
  both directions (MIDI effects produce MIDI), parameter changes of the
  block (automation), playhead (tempo, position, play status) and
  `isNonRealtime`. Synchronisation per block via two futex words: the host
  sets "compute block n", waits with a deadline for "done n". Measured in
  `bench/sandbox/` (section 4).
- **Control channel:** JUCE `ChildProcessCoordinator` (pipe) for
  everything outside the audio thread: loading, `prepareToPlay`, getting/
  setting state, parameter list and texts (`getText`), programs
  (`Presets.cpp:398–402, 488–491`), latency, bus layout
  (`Sidechain.cpp:67–70`), windows. A broken pipe reports a dead host
  immediately (see above), the 8 s ping is only a fallback.
- **Built-in plugins** (4OSC, sampler, limiter, dawd's feedback and
  sidechain pairs) stay in process — own code, no third-party risk.

## 3 The ways compared

| | (a) process per instance | (b) per manufacturer/format | (c) one host for all | (d) recovery only, no sandbox |
| --- | --- | --- | --- | --- |
| A crash hits | only this instance | all instances of the group | all third-party plugins | all of unidaw (restart) |
| Session keeps running | yes | yes | yes, all third-party plugins silent until the host restarts | no, restart ~1 s + loading |
| Extra latency | none (synchronous within the block) | none | none | none |
| Overhead per plugin and block | measured 40–60 µs median, ~0.1 ms max (512 frames, FIFO) | same | same, one thread per instance needed in the host (otherwise parallel graph paths queue up) | 0 |
| CPU (estimate) | 512 fr.: 10 plugins ≈ 4 % of one core; 64 fr./48 kHz ≈ 15 % | same | same | 0 |
| RAM (estimate) | + ~25–35 MB per instance (process base + plugin library per process) | + per group | + ~25 MB once | 0 |
| Offline render | synchronous without deadline; overhead per block slows down with many plugins (estimate up to ~30–40 %) | same | same | unchanged |
| Editor window | belongs to the host process | same | same | as today |
| Crash in the editor (Diva case) | instance gone, audio of the others keeps running | group gone | all third-party plugins gone | unidaw gone |
| Hanging plugin | deadline missed → silence in this block, unidaw stays usable | same | same | unidaw hangs |
| Effort | XL (infrastructure) | XL + S | XL − a bit (one process, simpler management) | M |
| Main risk | number of processes, RAM in large projects | grouping does not always fit (shared libraries of other manufacturers) | one crash reloads all plugins (seconds) | a crash stays a crash; mapping to the plugin not always clear |

After the infrastructure, the grouping (a/b/c) is only a key: instance →
host process. So unidaw can offer it as a setting like Bitwig and REAPER,
a default plus exceptions per plugin.

### Audio and MIDI transport

- **Synchronous within the same block** (recommended): the graph thread
  writes the block, wakes the host, waits with a deadline. No extra
  latency, no change to latency compensation. Measurement: section 4.
- **Offset by one block** (alternative): the host computes block n while
  unidaw outputs block n−1; the proxy reports one block of latency via
  `getLatencySamples`, the engine compensates it
  (`tracktion_ExternalPlugin.cpp:84–90`). Costs 11.6 ms (512) or 1.3 ms
  (64) when playing live. Not needed after the measurement.
- **Deadline:** live = remaining budget of the block (estimate: half of the
  budget, so that the rest of the graph gets done). Missed → output
  silent, counted in the status. Render = no hard deadline (e.g. 2 s); if
  the host dies during the render, the render aborts with an error instead
  of silently writing a wrong file.
- Tracktion computes the graph on several threads
  (`ThreadPoolStrategy::lightweightSemHybrid`,
  `modules/tracktion_engine/playback/tracktion_EditPlaybackContext.cpp:19`);
  the waiting graph thread sleeps in the futex, the host does the work.

### Parameters and automation

- Automation stays in unidaw (`AutomatableParameter`); the values travel
  with the block into the host.
- Changes in the editor (in the host) come back over the control channel
  (`setValueNotifyingHost` on the proxy) — so the comparison on closing
  (`PluginWindows.cpp`, `openedState`, decision
  2026-10-24-plugin-fenster-als-aktion) keeps working.
- Risk: plugins with dynamic parameters (Surge XT Effects renames "FX
  Parameter n" only after the first audio block,
  `docs/engine-bewertung.md`) — the proxy has to follow name changes.

### State (undo, edit file, recipes)

- `getStateInformation` is a call over the control channel. Undo takes a
  snapshot with `flushState` before and after every op
  (`dawd/source/Undo.cpp:109`) — that is then one round trip per
  third-party plugin plus the serialising in the host (which also happens
  today). Estimate: under 1 ms per plugin except for large states.
- The proxy remembers the last read state. If the host dies, this counts
  as the state for the restore; changes in the editor since the last read
  are lost.
- dawd's LV2/Tracktion patches for the "pending value without an audio
  block" (`docs/engine-bewertung.md`) take effect in the host or on the
  `ExternalPlugin` — they stay necessary and must be tested along in
  sandbox mode.

### Editor windows across the process boundary

- unidaw shows editors in their own top-level windows (`EditorWindow`,
  `dawd/source/PluginWindows.cpp:137–188`), not embedded in a unidaw UI.
  That is why **no XEmbed** is needed: the host process opens the window
  itself (title, position from `windows.json` over the control channel),
  reports moving and closing back.
- The engine expects a `juce::Component` as the window
  (`HeadlessUIBehaviour::createPluginWindow`). That a component without a
  desktop window is enough is already shown by `--window-sim` today
  (`SimWindow`, `PluginWindows.cpp:190–215`). A `RemoteWindow` following
  this pattern stands in unidaw for the window in the host. The op
  `pluginWindow` and the functions in `PluginWindows.h` stay (as intended
  in `PluginWindows.h:17–19` and `ARCHITECTURE.md`, plugin windows).
- Closing via the title bar calls `executeOp` with `pluginWindow {open:
  false}` today (`PluginWindows.cpp:165–181`); in the host this becomes a
  message to unidaw that takes the same path.
- If an embedded window is wanted after all (e.g. app shell, package 4):
  `juce::XEmbedComponent` exists (section 1); open whether it holds up
  with the plugins under XWayland.

### Detect a crash and restore

1. Detect: broken pipe in the control channel (immediately) or missed
   deadline in the RT channel + `waitpid`/`pidfd`. Measurement: dead
   worker detected after one deadline (11.7 ms), the others kept running
   (`crash-512`).
2. Mute the module (proxy outputs silence), status `crashed` in
   `routing.plugins[]`, entry in the event log, message in the flow UI.
3. Reload: restart the host, create the instance with the last state.
   Do **not** open windows automatically (Diva crashed precisely on
   opening). After two crashes in a short time the module stays off until
   an op `reloadPlugin` (and a button in the UI) brings it back — like
   Bitwig's "Reload Plug-in" (section 5).

### Effects on ops and tests

- Ops stay the same; new: status `crashed`/`sandbox` per module in
  `routingState`, op `reloadPlugin`, setting for the grouping (per
  config). All with UI (API-only counts as unfinished).
- Suite: a test plugin that crashes on command (extend the TestGain VST3
  in `plugins/` with a crash parameter); tests: crash → unidaw lives,
  module silent in the render, `reloadPlugin` brings the state back,
  undo/recipe/edit file the same as without sandbox. The suite opens no
  windows (`--window-sim`) — the host process needs the same switch.
- The many analysis ops render (analyze, compare*, renderStems, freeze).
  The overhead per block therefore hits unidaw harder than a DAW that
  mainly plays live — measure while building (`bench/engine` with
  third-party plugins). Calculation for the estimate "up to ~30–40 %": 16
  modules render 15× real time with one thread
  (`docs/engine-bewertung.md`) = 0.77 ms per block; 10 third-party
  plugins × 31 µs (measurement `render-512`) = 0.31 ms on top. With real,
  compute-heavy plugins the share is smaller.

### Way (d): crash recovery without sandbox

Today: autosave ~0.4 s after every mutation, restart via systemd
(`Restart=on-failure`, `RestartSec=1`), `--session` reopens the project
(`ARCHITECTURE.md`, crash protection; `dawd/source/main.cpp:109–127`).
Measured (2026-10-25, binary from main, `--no-audio`): start to `ping`
0.05 s, `treeOpen` with 3× Diva + 3× Surge XT 0.52 s. So the restart
itself is fast. What is missing:

1. **Map the crash to the plugin:** a signal handler (SIGSEGV, SIGBUS,
   SIGILL, SIGFPE, SIGABRT) writes a small `crash.json` into the run
   directory with `write()` and raises the signal again. Content: fault
   address and, if it lies in a plugin library, its name (address ranges
   collected in advance when the plugins are loaded — so the handler stays
   signal-safe), plus `CrashStackTracer::getCrashedPlugin` for the thread.
   The Diva crash was in the editor timer on the message thread, where no
   `CRASH_TRACER_PLUGIN` applies — the address is the more reliable way.
   Open: crashes in libc that a plugin triggers (the address then points
   to libc).
2. **Block list:** on start, unidaw reads `crash.json`. If the crash was in
   a plugin's editor, unidaw does not reopen its window; if it was in
   audio/loading and happened twice, unidaw loads the module **blocked**
   (module stays in the edit with its state, plugin not instantiated,
   silent). Message in `state`/UI, op to unblock. Prevents the crash loop.
3. **Workspace back:** the session file remembers open windows, play
   position and whether it was playing; after the restart the position is
   back, windows (except blocked ones) open. Whether unidaw keeps playing
   by itself: question for the maintainer (decision proposal).
4. **Scan in a child process:** the scan loads every plugin
   (`Processing.cpp:1805`); a plugin that crashes during the scan ends
   unidaw. Tracktion comes with the child-process scan (section 1, LV2 not
   covered). Side effect, measured: after the in-process scan, unidaw grew
   from 25 MB to 161 MB RSS — the scanned libraries stay loaded.

## 4 Measurement (bench/sandbox)

`bench/sandbox/shmbench.cpp`: host and worker processes, one slot per
worker in shared memory, futex wake-up, deadline = budget of the block.
What is measured is the overhead (round trip minus compute time in the
worker). Ryzen 7 4800H, kernel 7.0, SCHED_FIFO (allowed up to 95), two
other agents were building in parallel. Raw data:
`bench/sandbox/results-2026-10-25-ryzen7-4800h.csv`.

| Scenario | Budget | Overhead per plugin median / p99.9 / max | Sum per block max | Share of budget (max) |
| --- | --- | --- | --- | --- |
| in process (comparison) | 11.6 ms | 2.9 µs / 17 µs / 19 µs | 19 µs | 0.2 % |
| 1 plugin, 512 fr. | 11.6 ms | 55 µs / 104 µs / 107 µs | 107 µs | 0.9 % |
| 1 plugin, without FIFO | 11.6 ms | 72 µs / 484 µs / 982 µs | 982 µs | 8 % |
| 1 plugin, worker computes 2 ms | 11.6 ms | 64 µs / 490 µs / 518 µs | 518 µs | 4 % |
| chain of 8, 512 fr. | 11.6 ms | 45 µs / 437 µs / 567 µs | 1034 µs | 9 % |
| 8 parallel (thread per plugin) | 11.6 ms | 63 µs / 479 µs / 603 µs | 603 µs | 5 % |
| 1 plugin, 64 fr. / 48 kHz | 1.33 ms | 39 µs / 61 µs / 105 µs | 105 µs | 8 % |
| chain of 8, 64 fr. / 48 kHz | 1.33 ms | 15 µs / 44 µs / 49 µs | 297 µs | 22 % |
| render without clock, 512 fr. | — | 31 µs / 82 µs / 363 µs | — | — |

- No missed deadline in any run.
- 50 µs of busy waiting before the futex did not help reliably (chain 64:
  max 748 µs instead of 297 µs) — not needed.
- Crash (`crash-512`): worker 0 by SIGKILL, detected after 11.7 ms (one
  deadline), the three others ran on for 301 blocks without failure.
- Limits: gain instead of real plugins, no MIDI/playhead/parameters in the
  slot, windows not checked. The result only answers the core question:
  the synchronous way fits into the budget; at 64 frames and long chains
  it becomes noticeable (estimate: from ~20 third-party plugins in series,
  64 frames gets tight).

Memory (measured, binary from main, `--no-audio`, fresh config): unidaw
without a project 23 MB RSS (10 MB PSS); after the scan 161 MB; per Diva
instance +63 MB (first +72 MB), per Surge XT instance +24 MB. The plugin
costs are paid in every way; (a) pays the process base and the shared
parts of the plugin library once more per instance — hence the estimate
+ ~25–35 MB per instance.

## 5 What other hosts do (evidence only)

- **Bitwig Studio:** hosting modes "Within Bitwig", "Together" (all
  plugins together, separate from the audio engine), "By Manufacturer",
  "By Plug-in" (instances of the same plugin together) and "Individually"
  (one process per instance; selectable as an exception per plugin).
  After a crash, a message replaces the UI in the device panel, with
  "Reload Plug-in" and "Reload All Plug-ins". Left more safety, right less
  RAM. Source: Bitwig User Guide, "Plug-in Handling and Options",
  <https://bitwig.com/userguide/latest/vst_plug-in_handling_and_options>
  (retrieved 2026-10-25); <https://bitwig.com/support/technical_support/what-is-plug-in-crash-protection-26>.
  Bitwig does not state latency and CPU cost there — **no evidence**.
- **REAPER:** per plugin "Run as": native (a crash ends REAPER), "separate
  process" (all plugins marked like this in **one** process — one
  crashes, all crash, the session stays) and "dedicated process" (one
  process per plugin, own memory). According to the admin of the REAPER
  blog, no extra latency for 64-bit plugins in their own process; bridge
  windows appear as separate windows in the taskbar. Source:
  <https://reaper.blog/2012/02/run-plugin-as-dedicated-process/> (blog,
  not the manual; as of 2012).
- **Carla** (installed: package `carla` 2.5.10): option "Run plugins in
  bridge mode when possible" (`ENGINE_OPTION_PREFER_PLUGIN_BRIDGES`, off
  by default, "EXPERIMENTAL") and UI bridges (on by default) —
  `/usr/share/carla/carla_backend.py:931–938`, `carla_shared.py:292–293`.
  According to their symbols, the bridge binaries
  (`/usr/lib/carla/carla-bridge-native`, `-lv2-*`) use POSIX shared memory
  for an audio pool and one RT and one non-RT channel each
  (`/crlbrdg_shm_ap_`, `_rtC_`, `_nonrtC_`, `_nonrtS_`,
  `BridgeRtClientControl::waitForClient`), plus ping and the messages
  "bridge crashed" / "Timeout while waiting for a response from
  plugin-bridge" (`strings` on `libcarla_standalone2.so`). That the RT
  channel waits within the same block is derived from the names, not from
  the source code — **no evidence**.

## 6 Effort and risks

Scale: S < 1 day, M 1–3 days, L ≈ 1 week,
XL > 2 weeks; estimates ±50 %.

| Part | Effort | Reasoning |
| --- | --- | --- |
| (d) mapping + block list + workspace back + test | M | signal handler, `crash.json`, load block per module, session fields, UI message, test with crashing TestGain |
| Scan in a child process | S–M | Tracktion comes with it; dawd's own scan cache and LV2 (not covered) need adjusting |
| Sandbox infrastructure (a/b/c) | XL | worker mode (S–M), RT channel with MIDI/playhead/parameters/buses (M), proxy instance with parameters, texts, programs, latency, state (L), window in the host (M), crash/reload/status/UI (M), tests + measurement with real plugins (M) |
| Grouping (a/b/c) as a setting | S | only the key instance → process, once the infrastructure is in place |

Deviation: the longlist estimated M/L, `docs/engine-bewertung.md` L–XL.
This breakdown comes to XL because windows, state/undo and reloading are
included.

Risks of the sandbox:

- Plugins that want more from the host than `AudioPluginInstance` maps
  (VST3 context menus, host extensions) — open, check per plugin.
- Real-time priority of the host process: without SCHED_FIFO a 10× worse
  maximum (measurement). unidaw must set it for the host processes.
- More processes = more RAM; the OOM situation on this machine is known
  (parallel suites).
- Double test surface (with and without sandbox) for all third-party
  plugin tests.

Risks of (d): a crash stays a crash (short silence, restart); the mapping
to the plugin is not always clear; for sales this is not enough.

## 7 Recommendation

1. **Now (d) + scan in a child process** (M + S–M). This matches the
   occasion: Diva crashed in the editor; with (d) unidaw does not reopen
   the editor after the restart, restores position and windows and does
   not get into a loop. No change to the audio path, undo, render.
2. **Sandbox infrastructure (XL) later**, when one of these happens:
   crashes cost work despite (d), several unsafe third-party plugins are
   added, or sales start (package 5). Then synchronous within the block
   (no latency), host = unidaw binary, grouping as a setting with the
   default "per plugin" (a crash only hits instances of the same plugin,
   moderate RAM), exceptions "individually" and "in unidaw" per plugin.
3. Before building the sandbox: extend `bench/sandbox` with MIDI/playhead
   and measure with Diva/Surge in the host (render speed and 64 frames).
