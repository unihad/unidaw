#!/usr/bin/env bash
# Own fixes to Engine/JUCE (submodule), until they are upstream.
# Idempotent: patches already applied are skipped. Runs during the
# CMake configure and in tests/run.sh before the build.
#
# Versions: each applied version is kept as a copy in
# <Repo>/.dawd-patches/<Patch> (in the working tree of the submodule or of the
# engine copy, unversioned: a .gitignore with "*" in it; a copy of the
# engine folder takes the record along). If the patch file differs from it,
# apply.sh reverts the old version and applies the new one. If that does
# not work (the old version no longer reverses cleanly), it aborts with
# instructions. Without a record (first run, fresh copy) a patch that can
# be applied in reverse counts as applied and is recorded.
# Engine copy without .git (worktree): git apply runs there without a repo
# (GIT_CEILING_DIRECTORIES), otherwise it would find the surrounding repo and
# silently skip patches with a "diff --git" header ("Skipped patch").
# Test: tests/check_patches.sh.
#
#   juce-lv2-pending-parameters.patch — LV2: parameters set before the first
#     prepareToPlay() (or between two) were lost
#     (state is saved from the ports, the cache overwritten).
#     Upstream: bug report in the JUCE forum (Audio Plugins, 2026-10-16,
#     account unihad, waiting for moderation) — "[BR] LV2 hosting: parameter
#     values set before prepareToPlay() are lost". A PR needs the JUCE CLA.
#
#   juce-lv2-state-pending-parameters.patch — LV2: the saved state
#     (getStateInformation: edit file, undo snapshot, branch, recipe)
#     reads the control ports; but set values only reach the ports from the
#     parameter cache in the next processBlock(). Without an audio graph (no
#     device, --no-audio, after releaseIdleGraph) or before the next block
#     a fresh setParameter value was missing: setParameter, undo, redo → old
#     value (x42-eq). Now
#     getStateInformation writes the pending values into their ports first
#     (the same the next block would do; they stay pending). Only port
#     parameters — patch parameters (JUCE LV2s like testgain) still reach the
#     plugin only in run(). Builds on juce-lv2-pending-parameters.patch (apply
#     after it). Upstream: still open.
#
#   juce-lv2-ui-messages-prepare.patch — LV2: an open editor puts its
#     changes into the queue of the instance; only processBlock() empties
#     it. prepareToPlay() rebuilds the instance (including an empty queue) —
#     for an instance never prepared before, editor changes were lost.
#     Now the waiting messages move into the new instance.
#     Only backed by the code (without a display no real LV2 window in tests).
#     Builds on juce-lv2-pending-parameters.patch (apply after it).
#     Upstream: still open.
#
#   juce-lv2-bypass-notify.patch — LV2: JUCE shows the port lv2:enabled as
#     the parameter "Bypass" (inverted, BypassParameter). When JUCE reads the
#     control ports back after a block (or a value comes from the editor),
#     it reported the port value (enabled = 1) to the listeners instead of
#     the parameter value (Bypass = 0). Tracktion in-process reads getValue()
#     itself and noticed nothing; the plugin host of the sandbox passes the
#     reported value on to dawd: after the first render Bypass was
#     On, closing the window wrote it into the plugin and into the
#     edit file — dry (x42-eq, LSP Compressor).
#     Now it reports getValue().
#     Upstream: still open.
#
#   juce-lv2-preset-order.patch — LV2: the programs of a plugin are its
#     presets (pset:Preset). lilv returns them in a set ordered by the
#     memory address of the nodes (lilv_ptr_cmp), so program N loaded
#     another preset after a rebuild — the preset and sound catalogs of
#     MDA JX10 pointed at wrong presets. Now JUCE sorts the preset URIs:
#     the numbers stay the same as long as the installed presets do.
#     Upstream: still open.
#
#   juce-lv2-resource-folder-cleanup.patch — LV2: the format unpacks the
#     LV2 spec bundles (~100 files) into a TemporaryFile folder
#     (<tmp>/temp_<hex>) that only its destructor deletes. Every process
#     that died (SIGKILL in tests, crash, a killed scan child) left one
#     behind; on 2026-12-13 9114 of them used up the inodes of /tmp and the
#     suite failed with "No space left on device". Now the folder is
#     <tmp>/juce_lv2_<hex> with a lock file (flock) held while the process
#     lives; a new LV2 format first deletes the folders older than 60 s
#     whose lock is free. Test: lv2_temp_folder_flow. Upstream: still open.
#
#   tracktion-linux-worker-priority.patch — Linux: the audio workers of the
#     node player want SCHED_RR 99, fail at RLIMIT_RTPRIO (95) and run
#     without real time → dropouts under CPU load (~5 ms). With
#     TRACKTION_RT_PRIORITY they get SCHED_FIFO with a fixed priority; dawd
#     sets 10 (below the PipeWire daemon, 20 — above it, spinning workers
#     push out the graph). Measured on the Fireface UC 2026-10-17 (16 load
#     processes): before 2 dropouts in 75 s, with FIFO 10 none in 100 s,
#     with FIFO 80 one 37 ms stall.
#
#   tracktion-fourosc-wavetable-cache.patch — 4OSC: the band-limited
#     wavetables (per sample rate) hung only on the oscillators; with the
#     last 4OSC (every node change loads a new edit) they were freed
#     and recomputed on the message thread at the next play/render. Now
#     they stay until the process ends. Measured 2026-10-19 (agent project
#     nachbau-12, 6x 4OSC): first play after treeCheckout 1.1 s, of which
#     ~0.7 s tables. Upstream: still open.
#
#   tracktion-sampler-layers.patch — Sampler: velocity layers (minVelocity/
#     maxVelocity per sound), round-robin and choke groups (open hat
#     goes silent at the closed one), attack/release per sound, mute per
#     sound (no note starts it), gain per sound down to -96 dB (was -48).
#     New SOUND properties only when set — old edits load unchanged. For
#     setSamples/listSamples.
#     Upstream: still open.
#
#   tracktion-midi-pitchbend-reset.patch — MIDI clips: at the start of a clip
#     (and at every jump) the engine sends the last value of each
#     controller before the position, but for pitch bend nothing if there is
#     none — the instrument kept the bend of an earlier clip, play
#     or render; a deleted bend curve left the 4OSC detuned until the
#     edit was reloaded. Now
#     without a bend value at the start the center (8192) is sent. Only the
#     MidiNode path (arranger clips with proxyAllowed, default);
#     LoopingMidiNode (launcher) and MPE unchanged. Decision
#     2026-10-24 (M1).
#     Upstream: still open.
#
#   tracktion-fourosc-units.patch — 4OSC: units in the display text, so that
#     real is the displayed number (decision 2026-10-24-einheiten-real,
#     decisions E1, E5): Fine Tune in "ct", Level (Master) in
#     "dB", Pan as "-50%" .. "50%" (L negative) instead of "50L"/"50R" —
#     before, listParameters reported real 50 for both sides. Only the text
#     changes, saved values stay. Own adjustment, not for upstream.
#
#   tracktion-flush-pending-values.patch — some values reach a plugin only
#     in its next audio block: LV2 patch parameters (JUCE LV2s like
#     testgain), the component of a VST3 that does not take them from the
#     controller (Dragonfly), messages of an open LV2 editor. Without a
#     running graph (no device, --no-audio, after releaseIdleGraph) the block
#     never comes: edit file, undo snapshot and branch had the old value.
#     Restored LV2 patch parameters likewise only reach the parameters from a
#     block (listParameters showed the old value after undo/treeOpen).
#     Now, when saving (flushPluginStateToValueTree) and after restoring a
#     new instance, only the affected plugin gets 1 sample of silence — only
#     without a graph; if it is not prepared, it is prepared once and stays
#     so (as after releaseIdleGraph).
#     0 samples were not enough for Dragonfly VST3 (decisions L1x,
#     L-a, L-b). Reproduced
#     2026-10-24/25 with lv2_state_without_graph_flow (testgain LV2, Dragonfly
#     VST3: setParameter, undo, redo, treeOpen, branch, checkout without render).
#
#   tracktion-fourosc-phase-seed.patch — 4OSC: every note start draws the
#     start phase of the oscillators from a juce::Random with a random seed
#     (MultiVoiceOscillator::start, utilities/tracktion_Oscillators.cpp) —
#     two renders of the same project differed sample by sample, measured
#     values scattered (package 13). Now FourOscPlugin::initialise() sets a
#     fixed seed per voice and oscillator: the same render is sample-identical,
#     each note still starts with its own phase. Likewise the
#     noise wave (std::default_random_engine per oscillator,
#     tracktion_Oscillators.h) and the random wave of the LFOs (juce::Random {1}
#     per voice, SimpleLFO in tracktion_FourOscPlugin.h) start again there at
#     their default seed — before, they kept running across renders, every
#     render sounded different (2026-10-25). Comes after
#     tracktion-fourosc-units.patch.
#     Decision 2026-10-25 (Q5-b). Upstream: still open.
#
#   juce-vst3-process-runloop.patch — VST3 on Linux: every editor window
#     gave the plugin its own IRunLoop, which died with the window. u-he
#     Diva remembers the run loop of the first editor (never unregisters its
#     timer) and calls it again at the second: crash when reopening
#     the window (gdb 2026-10-25: timer on run loop 0x…efa88, no
#     unregisterTimer, second window at the same address, crash with rdi =
#     old run loop). Now one run loop for the whole process, never
#     destroyed. Surge XT and Dragonfly opened several times before as well.
#     Upstream: still open.
#
#   tracktion-explicit-value-on-save.patch — saved state (edit file,
#     undo snapshot, branch): a parameter with an attached value writes
#     its current (modulated) value asynchronously into the ValueTree;
#     flushState stores the set value separately ("parameters") only if
#     the current value differs from it. Right after clearModifier the
#     current value is already the set one again, but the ValueTree still
#     holds the modulated one — the snapshot after that (redo) loaded it as
#     the new base value. How far off it was depended on whether the device
#     had modulated the fader at the stop position before: under load
#     +5.2 dB instead of 0 (lfo_flow red). Now flushState also stores
#     the set value when the ValueTree differs.
#     Upstream: still open.
#
#   tracktion-midi-rescan-while-recording.patch — MIDI device list: the engine
#     checks the ALSA MIDI ports every 4 s. If a port appears or disappears
#     (any program on the machine, also aseqdump), it rebuilds the
#     devices of all playback contexts (clearAllContextDevices → clearNodes
#     with discardRecordings): a running recording was discarded, the
#     transport stopped, `record off` reported "not recording".
#     Likewise the first MIDI scan
#     of an instance during an audio recording. Now the new list waits
#     until no transport is recording (checked every second). Reproduced
#     2026-10-26 with aseqdump (port comes / goes) and monitor midi during
#     an audio recording. Upstream: still open.
#
#   tracktion-rubberband-start-delay.patch — real-time Rubberband (clips with
#     autoTempo, warped, pitch): after every restart of the stretcher (clip
#     start, loop restart, jump) the wrapper discarded the latency
#     (getStartDelay, 512 samples) only block by block (256) and already
#     output 256 samples in the same call — latency instead of audio; the
#     real first 256 samples were dropped as "latency" in the next call. An
#     onset exactly at the clip or loop start lost up to 5.8 ms (after that
#     everything was right). Now first all of the latency is dropped, then
#     output. Reproduced without the engine (Rubberband alone, call pattern
#     of the wrapper) and with stretch_edge_flow (2026-10-26). Upstream: still
#     open.
#
#   tracktion-channel-remap-shared-buffer.patch — clips on a track with
#     different channel counts (mono next to stereo): the engine lifts the
#     mono clip to stereo with a ChannelRemappingNode; in the CombiningNode
#     all nodes of the clip chain write into the same buffer, the remap node
#     read its input from its own, not cleared output and
#     added it onto itself — the mono clip sounded twice as loud (+6 dB, L
#     and R). Found 2026-10-26 with processClip (computes in stereo; a
#     mono half after splitClip next to the computed one). Now the
#     node copies the input aside and starts with silence when input and
#     output share the memory. Upstream: still open.
#
#   tracktion-fourosc-unison-pan.patch — 4OSC: with unison (more than one
#     voice per oscillator) MultiVoiceOscillator::process used only
#     spread, pan had no effect — pan 1 hard left and pan 2 hard right
#     changed neither level L/R nor correlation (field test 1m P7: synth with
#     4 voices, spread ±80–100 %). Now pan works as a balance on top of the
#     spread setting, as with one voice; in the center every sound stays
#     sample-identical (factor 1). Reproduced 2026-10-26 with fourosc_pan_flow.
#     Upstream: still open.
#
#   juce-vst3-sync-controller.patch — VST3: setStateInformation syncs the
#     controller with the new state right away. But Surge XT takes over a
#     state only in the next block (patch loading in the audio thread) and
#     afterwards reports the new values neither through the controller nor
#     through output parameters (log 2026-10-29: only restartComponent
#     kParamValuesChanged at setState, then kParamTitlesChanged from
#     Surge's own message thread, never an output parameter). The
#     parameters showed the values of the previous state until the next
#     setState; a setParameter to the old value never arrived. The new
#     titles came asynchronously (triggerAsyncUpdate) only after the running op.
#     Now there is AudioPluginExtensions::VST3Client::
#     syncControllerWithComponent(): state of the component to
#     setComponentState of the controller, then reread titles and values —
#     dawd calls it after the plugin got a block.
#     Upstream: still open.
#
#   tracktion-refresh-parameter-values.patch — ExternalPlugin::
#     refreshParameterValues() public: otherwise the engine's parameters
#     take over new values of the plugin only in the next round of the
#     message loop (AsyncUpdater per parameter). Needed after
#     syncControllerWithComponent so that the same op sees the values.
#     Upstream: still open.
#
#   tracktion-warp-realtime.patch — warp in real time with one stretcher:
#     the engine's WarpMap ran through its own stretcher before the
#     tempo stretcher with one tempo per block and hit the beats only to
#     ±20 ms (120 BPM) or ~90 ms (60 BPM); before the first marker the
#     source time was wrong (mirrored). Now the TimeRangeReader maps the
#     warp time of each block to the source time (position stays on the grid),
#     the one TimeStretchReader sets its ratio per fed-in
#     piece from the map at the point Rubberband is currently computing (384
#     samples behind the feed) — ±4.5 ms measured in the render (44.1 and
#     48 kHz, 0.7x–1.45x). Plus EngineBehaviour::getWarpPointsForClip: points
#     the application manages itself (dawd: DAWDWARP), without the
#     WarpTimeManager. Replaces the offline render of warpClip.
#     Upstream: still open.
#
#   tracktion-edit-file-writer-stop.patch — saving (EditFileOperations,
#     in dawd after every mutation): the writer thread for the temp file is
#     a shared resource and ends with the last EditFileOperations.
#     Its destructor woke it via flushAllFiles() and only then set
#     the exit flag; stopThread() wakes only the thread's own event,
#     not its waiter. If the thread got its turn in between under load, it
#     slept again in waiter.wait (1000): saving held the message thread for
#     1.0 s (warpClip in warp_realtime_flow next to the suite, measured
#     2026-11-20: saveCurrentEdit 1003 ms, rest of the op < 10 ms).
#     Now first the exit flag, then wake the waiter. Upstream: still open.
#
#   tracktion-save-replace-file.patch — saving (EditFileOperations::save):
#     the engine first writes .tmp_<Edit> and then moved the file onto the
#     edit file with File::moveFileTo. JUCE first deletes the target
#     and renames afterwards: for a moment the node file did not exist
#     (listen_flow under load: "No such file" right after renderNode, an
#     autosave was running; a crash in the gap left only .tmp_node-N behind).
#     Now File::replaceFileIn — one rename() over the old file, like
#     XmlElement::writeTo. Upstream: still open.
#
#   tracktion-midi-rescan-while-playing.patch — rebuilding the devices of a
#     playback context (releaseDeviceList: MIDI port comes or goes, also
#     the second MIDI scan of a fresh instance; change of the audio device)
#     calls clearNodes, and that stops the playhead. The transport timer then
#     saw "transport playing, playhead not" and ended playback:
#     listen_flow under load saw playing false at position 0 after play + solo.
#     Now
#     the playhead keeps running if it was running and no recording is
#     running (clearNodes discards that; during a recording the MIDI list
#     waits anyway, tracktion-midi-rescan-while-recording.patch); the graph is
#     built by the following restart. Upstream: still open.
#
#   tracktion-automation-bezier-render.patch — automation curves with a
#     bend (point curve != 0): AutomationCurve::getValueAt and the curve editor
#     put the Bezier control point at curve * 2 (limited to -1..1), the
#     AutomationIterator of playback and render at curve. The same curve
#     sounded flatter than its value at the playhead and its drawing
#     (curve 0.25: the render bent half as much). Now the iterator uses
#     curve * 2 as well. Upstream: still open.
#
#   tracktion-rack-automation-mode.patch — automation recording: the mode
#     (touch/latch/write) comes from the owner track of a parameter; a plugin
#     inside a rack has none (getOwnerTrack is nullptr), so its moves were
#     never recorded and write did not punch it in at play start. Now
#     getAutomationMode falls back to the track holding an instance of the
#     rack, and the write punch-in asks getAutomationMode per parameter.
#     unidaw modules are plugins in racks (automationRecord). Upstream: still
#     open.
#
#   tracktion-write-punch-in-set-value.patch — automation recording, write
#     mode: the punch-in at play start wrote the base value of a parameter
#     with a curve. As soon as playback runs, the base value follows the old
#     curve, so whether the set value or the old curve value landed depended
#     on when the change message of the transport arrived (under load: the
#     old curve was kept). Now it writes the set (explicit) value. Builds on
#     tracktion-rack-automation-mode.patch (apply after it). Upstream: still
#     open.
#
#   tracktion-automation-record-one-entry.patch — automation recording: a
#     plugin initialised during playback (graph rebuilt after an edit change)
#     resets the recording status of its parameters while their entries in
#     the AutomationRecordManager stay. The next move then added a second
#     entry for the same parameter; its changes all went to the first one, and
#     the flush timer read the first change of the empty entry — segfault,
#     typically in the second latch pass after a fader move (playback seemed
#     to ignore stop and the song end, because unidaw was gone). Now one entry
#     per parameter; an entry without changes is skipped by the flush and
#     dropped at punch-out. Upstream: still open.
#
#   tracktion-midi-timecode-source-id.patch — MTC chase: Edit::
#     setCurrentMidiTimecodeSource and setCurrentMidiMachineControlSource store
#     the device ID ("midiin_…"), updateMidiTimecodeDevices compared it with
#     the device name. No input ever read timecode or MMC, and every play
#     (TransportControl calls updateMidiTimecodeDevices) switched a reader
#     set by hand off again. Now it compares the ID. Found 2026-12-05 with
#     midiChase (midi_chase_flow). Upstream: still open.
#
#   tracktion-midi-timecode-stop-timer.patch — MTC chase: the
#     MidiTimecodeReader called juce::Timer::startTimer on the MIDI thread
#     for every quarter frame, while the message thread stopped the same
#     timer (end of the quarter frames, full frame, play). juce::Timer is not
#     thread safe: the race could leave the timer marked as running but out
#     of the timer queue — it never fired again and the transport played on
#     after the timecode ended (midi_chase_flow, rarely, in the full suite
#     under load, 2026-12-06). Now the MIDI thread only notes the time of the
#     last quarter frame (atomic) and posts one message; the message thread
#     runs a 20 ms timer and stops 100 ms after the last quarter frame (200 ms
#     after play, as before). The watch (time of the last quarter frame,
#     watching) lives with the PhysicalMidiInputDevice, not with the reader:
#     a rescan of the MIDI devices (an ALSA port comes or goes — the MTC
#     sender itself when it ends) rebuilds the playback contexts and their
#     readers; a reader built while the device watches takes the watch and
#     the time to stop at over.
#     Before, a rescan right after the last quarter frame left no one to
#     stop (midi_chase_flow under load, 2026-12-07). Upstream: still open.
#
#   tracktion-level-measurer-audio-tap.patch — LevelMeasurer: optional
#     AudioTap that gets the audio of every processBuffer call on the audio
#     thread. The live analyzer (spectrum, goniometer, LUFS of one track)
#     taps the level meter at the end of a track chain this way without a
#     plugin in the edit. Feature, no fix. Upstream: still open.
#
#   tracktion-controller-edit-all-devices.patch — control surfaces:
#     ExternalControllerManager::setCurrentEdit handed the new edit (and the
#     selection manager) only to the devices with an input. A device without
#     one — a Mackie extender whose input was just set to none — kept a raw
#     pointer to the old edit. After the edit was deleted (auto-branch, undo,
#     node switch) its refresh timer (100 ms after a port change) or its next
#     input read the deleted edit: SIGSEGV in ExternalController::
#     updateDeviceState (gdb 2026-12-08, mackie_sim_flow with a slow message
#     thread; mackie_xt_stale_edit_flow). Now every device gets it.
#     Upstream: still open.
#
#   tracktion-mono-render-sum.patch — render with mustRenderInMono: the
#     channel map took only the first graph channel, a part panned right
#     was missing from the mono file. Now all graph channels are summed,
#     each at 1/n (L+R at -6 dB: a centred part keeps its level). For
#     render/renderBatch/renderStems with channels: 1 (render_mono_flow).
#     Upstream: still open.
#
#   tracktion-automation-source-list-thread.patch — the list of modifiers of
#     a parameter (AutomationSourceList) is created on first use and adds a
#     listener to the ValueTree of the edit. For a parameter with only a curve
#     that first use was updateFromAutomationSources on an audio thread, at
#     the same time as the message thread or a second worker: two threads
#     changed the same listener list, the edit read freed memory when it was
#     closed (SIGSEGV in ValueTree::SharedObject::sendParentChangeMessage,
#     2026-12-22, once under load). Now the audio threads only use a list the
#     message thread has finished; without one there is no modifier to visit.
#     A list created off the message thread is logged
#     (automation_source_thread_flow). Upstream: still open.
#
#   tracktion-automation-source-list-swap.patch — the message thread swaps
#     AutomationSourceList::cachedSources when a modifier (LFO, step, macro)
#     is added or removed, the audio threads copy that pointer without a lock:
#     one could read it, the message thread free the list, and the audio
#     thread then use freed memory. Found with ThreadSanitizer (2026-12-23),
#     no crash known. Now a spin lock covers only the copy and the swap, and
#     the message thread keeps a replaced list until no audio thread holds it,
#     so the sources are never deleted on an audio thread. The environment
#     variable UNIDAW_MODIFIER_RACE_SIM stretches the window for the test
#     (modifier_swap_flow). Builds on
#     tracktion-automation-source-list-thread.patch (apply after it).
#     Upstream: still open.
#
#   juce-xembed-resize-after-close.patch — plugin windows on Linux:
#     XEmbedComponent answers a ConfigureNotify of the embedded window with a
#     delayed call (callAsync) that kept a bare `this`. If the window was
#     closed before the call arrived, it read freed memory: SIGSEGV of unidaw
#     or the plugin host (rarely, under load, 2026-12-23). Now the call holds
#     a SafePointer to the component and does nothing once it is gone
#     (plugin_window_close_resize_flow). Upstream: still open.
set -e
# Called from a hook in a linked worktree, the script inherits GIT_DIR/
# GIT_INDEX_FILE; then `git -C <juce> apply` checked against the wrong repo.
unset GIT_DIR GIT_INDEX_FILE GIT_WORK_TREE
root="$(cd "$(dirname "$0")/../.." && pwd)"
git_apply () {   # git_apply <repo> <arguments for git apply …>
    # Do not search beyond the repo folder: without its own .git, git would
    # otherwise find the surrounding repo (worktree), paths from "diff --git"
    # patches would count relative to its root, would lie outside the folder
    # and be skipped silently — both checks would always succeed.
    GIT_CEILING_DIRECTORIES="$(dirname "$1")" git -C "$1" apply "${@:2}"
}
apply () {   # apply <repo path relative to root> <patch>
    local repo="$root/$1" patch="$root/dawd/patches/$2"
    local state="$repo/.dawd-patches/$2"           # applied version
    if [ -f "$state" ] && cmp -s "$state" "$patch" &&
       git_apply "$repo" --reverse --check "$patch" 2>/dev/null; then
        return 0                                   # already in, same version
    fi
    if [ -f "$state" ] && ! cmp -s "$state" "$patch"; then   # new version
        if git_apply "$repo" --reverse --check "$state" 2>/dev/null; then
            git_apply "$repo" --reverse "$state"
            rm "$state"
            echo "dawd/patches: $2 alte Fassung zurückgenommen"
        elif ! git_apply "$repo" --reverse --check "$patch" 2>/dev/null; then
            echo "dawd/patches: $2 hat eine neue Fassung; die alte ($1/.dawd-patches/$2)" >&2
            echo "  lässt sich nicht zurücknehmen (spätere Patches darüber, Datei von Hand geändert?)." >&2
            echo "  Von Hand: $1 zurücksetzen — Submodul: git -C $1 checkout -- . && rm -r $1/.dawd-patches;" >&2
            echo "  Engine-Kopie ohne .git: neu kopieren —, dann apply.sh neu." >&2
            exit 1
        fi
    fi
    if git_apply "$repo" --reverse --check "$patch" 2>/dev/null; then
        record "$repo" "$patch" "$state"
        echo "dawd/patches: $2 schon drin, Fassung vermerkt"
    elif git_apply "$repo" --check "$patch" 2>/dev/null; then
        git_apply "$repo" "$patch"
        record "$repo" "$patch" "$state"
        echo "dawd/patches: $2 angewendet"
    else
        echo "dawd/patches: $2 passt nicht mehr (Submodul aktualisiert?) — prüfen, ob upstream behoben" >&2
        exit 1
    fi
}
record () {   # record <repo> <patch> <record>: record the applied version
    mkdir -p "$1/.dawd-patches"
    [ -f "$1/.dawd-patches/.gitignore" ] || echo '*' > "$1/.dawd-patches/.gitignore"
    cp "$2" "$3"
}
# tests/check_patches.sh only loads the functions
[ "${BASH_SOURCE[0]}" != "$0" ] && return 0
apply tracktion_engine/modules/juce juce-lv2-pending-parameters.patch
apply tracktion_engine/modules/juce juce-lv2-state-pending-parameters.patch
apply tracktion_engine/modules/juce juce-lv2-ui-messages-prepare.patch
apply tracktion_engine/modules/juce juce-lv2-bypass-notify.patch
apply tracktion_engine/modules/juce juce-lv2-preset-order.patch
apply tracktion_engine/modules/juce juce-lv2-resource-folder-cleanup.patch
apply tracktion_engine/modules/juce juce-vst3-process-runloop.patch
apply tracktion_engine tracktion-linux-worker-priority.patch
apply tracktion_engine tracktion-fourosc-wavetable-cache.patch
apply tracktion_engine tracktion-sampler-layers.patch
apply tracktion_engine tracktion-midi-pitchbend-reset.patch
apply tracktion_engine tracktion-fourosc-units.patch
apply tracktion_engine tracktion-flush-pending-values.patch
apply tracktion_engine tracktion-fourosc-phase-seed.patch
apply tracktion_engine tracktion-explicit-value-on-save.patch
apply tracktion_engine tracktion-midi-rescan-while-recording.patch
apply tracktion_engine tracktion-rubberband-start-delay.patch
apply tracktion_engine tracktion-channel-remap-shared-buffer.patch
apply tracktion_engine/modules/juce juce-vst3-sync-controller.patch
apply tracktion_engine tracktion-fourosc-unison-pan.patch
apply tracktion_engine tracktion-refresh-parameter-values.patch
apply tracktion_engine tracktion-warp-realtime.patch
apply tracktion_engine tracktion-edit-file-writer-stop.patch
apply tracktion_engine tracktion-save-replace-file.patch
apply tracktion_engine tracktion-midi-rescan-while-playing.patch
apply tracktion_engine tracktion-automation-bezier-render.patch
apply tracktion_engine tracktion-rack-automation-mode.patch
apply tracktion_engine tracktion-write-punch-in-set-value.patch
apply tracktion_engine tracktion-automation-record-one-entry.patch
apply tracktion_engine tracktion-midi-timecode-source-id.patch
apply tracktion_engine tracktion-midi-timecode-stop-timer.patch
apply tracktion_engine tracktion-level-measurer-audio-tap.patch
apply tracktion_engine tracktion-controller-edit-all-devices.patch
apply tracktion_engine tracktion-mono-render-sum.patch
apply tracktion_engine tracktion-automation-source-list-thread.patch
apply tracktion_engine tracktion-automation-source-list-swap.patch
apply tracktion_engine/modules/juce juce-xembed-resize-after-close.patch
