#pragma once

#include <tracktion_engine/tracktion_engine.h>

#include <functional>
#include <optional>

namespace te = tracktion;

// Plugin sandbox, phase 1–4 (docs/plugin-sandboxing.md, decision
// docs/decisions/2026-10-25-plugin-sandboxing.md): VST3 and LV2 plugins
// (LV2 since phase 4) run in their own host process (dawd --plugin-host). In dawd there is a
// proxy (RemotePluginInstance) — the engine sees a normal
// ExternalPlugin. Audio, MIDI, parameters and playhead go per block
// synchronously via shared memory (memfd + futex) into the host and back in the same
// block; loading, prepareToPlay, state, programs, parameter texts,
// bus layout and the editor window via a control channel in the same
// memory. What the plugin changes itself (editor, modulation, new names)
// comes back to dawd via a return path in memory (phase 2).
// Phase 3: grouping (default "per plugin": all instances of a plugin in
// one host process; per plugin "single" = one per instance, "dawd" = in
// process), restart with the last state after a crash or hang,
// block list against crash loops, plugin scan in a child process.
//
// Switch: on by default (since phase 3). Environment variable
// UNIDAW_PLUGIN_SANDBOX=0 at startup turns it off — then dawd stays as before the
// sandbox (the engine factory is not replaced, scan in process).
namespace dawd
{
    // Sandbox on? (default; off with UNIDAW_PLUGIN_SANDBOX=0)
    bool pluginSandboxRequested();

    // Replaces PluginManager::createPluginInstance: VST3 and LV2 via the
    // host process, everything else (built-in) in process as before
    void installPluginSandbox (te::Engine&);

    // Grouping setting per plugin (<config>/plugin-hosting.json):
    // "plugin" (default) | "single" | "dawd". Applies to newly loaded instances.
    void setPluginHostingFile (const juce::File&);
    // "" = not applicable (switch off, built-in plugin, other format)
    juce::String pluginHostingMode (te::Plugin&);
    // "" = set, else error text
    juce::String setPluginHostingMode (te::Plugin&, const juce::String& mode);

    // reloadPlugin: lift the block for the plugin and, if its host is not
    // running, reload it ("" = running, else error text)
    juce::String reloadSandboxedPlugin (te::Plugin&);
    // "" = fine (or not in the sandbox), else why the host is not running
    juce::String sandboxProblem (juce::AudioPluginInstance&);
    // Counts on every failure, restart, block — the UI polls it with
    // position and then reloads the state
    uint32_t sandboxStatusSeq();
    // A plugin came alive outside the sandbox bookkeeping (loaded after a late
    // scan): raises sandboxStatusSeq
    void notePluginStatusChange();
    // Called (message thread) when the host of an instance is gone —
    // dawd then closes an open window of the module
    void setPluginHostLostHandler (std::function<void (juce::AudioPluginInstance&)>);

    // Proxy?
    bool isSandboxed (const juce::AudioPluginInstance*);
    bool isSandboxed (te::Plugin&);

    // Take over the host's reports now (values from editor/plugin, gestures,
    // new parameter names) and check the host (gone: reload); otherwise
    // a timer does this every 50 ms. Only on the message thread — executeOp calls it
    // before every op
    void syncSandboxedPlugin (te::Plugin&);
    void syncSandboxedPlugins (te::Edit&);

    // VST3 in the host: sync the controller with the component state, then
    // fetch names and values (syncPluginParameters in EngineHelpers). Only on the
    // message thread; false = not in the sandbox or host gone
    bool syncSandboxedController (te::Plugin&);

    // LV2 in the host with an open editor: mark values as pending, so that the
    // next save without a graph gives the plugin a block (the editor's reports
    // wait for it in the host). Message thread.
    void markLv2EditorPending (te::Plugin&);

    // Editor window in the host process (PluginWindows, phase 2): a separate
    // top-level window of the host. "" = open, else error text
    juce::String openSandboxWindow (juce::AudioPluginInstance&, const juce::String& title, juce::Point<int> at);
    void moveSandboxWindow (juce::AudioPluginInstance&, juce::Point<int> at);
    void closeSandboxWindow (juce::AudioPluginInstance&);

    // outer: position including title bar, as soon as the host knows the frame;
    // closeRequested: click on close since the last query
    struct SandboxWindowEvents
    {
        std::optional<juce::Point<int>> outer;
        bool closeRequested = false;
    };

    SandboxWindowEvents pollSandboxWindow (juce::AudioPluginInstance&);

    // --window-sim: turn a control in the host, as the plugin's UI
    // does — the change comes back via the return path ("" = ok)
    juce::String turnSandboxedKnob (juce::AudioPluginInstance&, int index, float value);

    // {pid, missedBlocks, failed, group, state, crashes, restarts, message?}
    // of the host process or void (not in the sandbox)
    juce::var sandboxInfo (te::Plugin&);

    // Sum of failures (deadline missed, host dead) of all proxies
    // of an edit — a render compares before/after and then aborts with an
    // error instead of silently delivering a wrong file
    juce::int64 sandboxFailureCount (te::Edit&);
    juce::String sandboxFailureText (te::Edit&);

    // Plugin scan in a child process (dawd --plugin-scan): per file the found
    // plugins or why not (crash, deadline). If a plugin crashes, a new
    // child tries it once more, then continues with the next file. pending: the file took longer than
    // 10 s, its scan goes on in the background — the result comes later
    // through takeLateScanResults (message thread polls it). After 2 s
    // without an answer a new child scans the files behind it in parallel.
    struct PluginScanResult
    {
        std::vector<juce::PluginDescription> descs;
        juce::String error;
        bool pending = false;
    };

    struct LateScanResult
    {
        juce::String format, file;
        PluginScanResult result;
    };

    std::vector<PluginScanResult> scanPluginFilesInChild (const juce::String& format, const juce::StringArray& files);
    std::vector<LateScanResult> takeLateScanResults();
    int runPluginScan (int outFd, const juce::String& format, const juce::StringArray& files);

    // Host mode: dawd --plugin-host <socket-fd> --parent <pid>; returns only
    // on exit (return value = exit code)
    int runPluginHost (int sock, int parentPid);
}
